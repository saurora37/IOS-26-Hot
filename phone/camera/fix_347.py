#!/usr/bin/env python3
p = 'src/inject_media.c'
s = open(p).read()

# 1) Runtime method hooks for the two nextVideo selectors must route through our working hook.
s = s.replace('(IMP)probe_next_video_output, &original_next_video_output',
              '(IMP)method_next_video_output, &original_next_video_output')
s = s.replace('(IMP)probe_next_video_output_shared, &original_next_video_output_shared',
              '(IMP)method_next_video_output_shared, &original_next_video_output_shared')

# 2) Forward declarations before replacements[].
anchor = 'static struct replacement {\n'
decl = ('static id method_next_video_output(id self, SEL selector, int device_type);\n'
        'static id method_next_video_output_shared(id self, SEL selector, int device_type, bool *shares);\n\n')
if 'static id method_next_video_output(' not in s:
    i = s.index(anchor)
    s = s[:i] + decl + s[i:]

# 3) Wrappers calling the existing two-argument hook core.
anchor = 'static void\npatch_next_video_output(void)'
defs = '''static id
method_next_video_output(id self, SEL selector, int device_type)
{
    return hooked_next_video_output(self, device_type);
}

static id
method_next_video_output_shared(id self, SEL selector, int device_type, bool *shares)
{
    if (shares != NULL) {
        *shares = false;
    }
    return hooked_next_video_output(self, device_type);
}

'''
if 'method_next_video_output(id self, SEL selector, int device_type)\n{' not in s:
    i = s.index(anchor)
    s = s[:i] + defs + s[i:]

# 4) Do not permanently mark a class method done when it is missing or mismatched:
#    these selectors can appear only after a later image load attaches its category.
old = '''\t\tr->done = true;
\t\tmethod = r->instance ? class_getInstanceMethod(cls, sel_registerName(r->selector)) :
\t\t    class_getClassMethod(cls, sel_registerName(r->selector));
\t\toriginal = method ? method_getImplementation(method) : NULL;
\t\tif (original == NULL || (uintptr_t)original != r->expected + slide) {
\t\t\tsay("hakios: %c[%s %s]: found %#lx, expected %#lx; left alone\\n", r->instance ? '-' : '+', r->class_name,
\t\t\t    r->selector,
\t\t\t    original ? (uintptr_t)original - slide : 0, r->expected);
\t\t\tcontinue;
\t\t}
\t\tif (r->original != NULL) {
\t\t\t*r->original = original;
\t\t}
\t\tmethod_setImplementation(method, r->replacement);
\t\tsay("hakios: mediaserverd: %c[%s %s] replaced\\n", r->instance ? '-' : '+', r->class_name, r->selector);'''
new = '''\t\tmethod = r->instance ? class_getInstanceMethod(cls, sel_registerName(r->selector)) :
\t\t    class_getClassMethod(cls, sel_registerName(r->selector));
\t\toriginal = method ? method_getImplementation(method) : NULL;
\t\tif (original == NULL || (uintptr_t)original != r->expected + slide) {
\t\t\tstatic unsigned char warned[64];
\t\t\tif (i < sizeof(warned) && !warned[i]) {
\t\t\t\twarned[i] = 1;
\t\t\t\tsay("hakios: %c[%s %s]: found %#lx, expected %#lx; will retry on later image load\\n", r->instance ? '-' : '+',
\t\t\t\t    r->class_name, r->selector,
\t\t\t\t    original ? (uintptr_t)original - slide : 0, r->expected);
\t\t\t}
\t\t\tcontinue;
\t\t}
\t\tif (r->original != NULL) {
\t\t\t*r->original = original;
\t\t}
\t\tmethod_setImplementation(method, r->replacement);
\t\tr->done = true;
\t\tsay("hakios: mediaserverd: %c[%s %s] replaced\\n", r->instance ? '-' : '+', r->class_name, r->selector);'''
if 'will retry on later image load' not in s:
    if old not in s:
        raise SystemExit('fix_347: image_added anchor missing')
    s = s.replace(old, new, 1)

open(p, 'w').write(s)
print('fix_347 ok')
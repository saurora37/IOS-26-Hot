#!/usr/bin/env python3
p = 'src/inject_media.c'
s = open(p).read()

# remember the preview output pointer so the movie pipeline never steals it as a "spare"
old_sig = '''static id
probe_source_preview_output(id self, SEL selector)
{
\tid value = ((id (*)(id, SEL))original_source_preview_output)(self, selector);
\tstatic unsigned said;
'''
new_sig = '''static id last_source_preview_output;

static id
probe_source_preview_output(id self, SEL selector)
{
\tid value = ((id (*)(id, SEL))original_source_preview_output)(self, selector);
\tstatic unsigned said;

\tif (value != NULL) {
\t\tlast_source_preview_output = value;
\t}
'''
if 'last_source_preview_output' not in s:
    if old_sig not in s:
        raise SystemExit('fix_349: preview output hook anchor missing')
    s = s.replace(old_sig, new_sig, 1)

old_loop = '''    for (i = 0; i < n && i < 16; i++) {
        id o = (id)CFArrayGetValueAtIndex((CFArrayRef)outputs, i);
        id oc = bwoutput_consumer(o);
        say("hakios: mediaserverd: probe   srcout[%ld] output=%p class=%s consumer=%p\\n", (long)i, o,
            o != NULL ? object_getClassName(o) : "(null)", oc);
        if (o != NULL && o != current && oc == NULL) {
            return o;
        }
    }
    return nil;'''
new_loop = '''    {
        id first_free = nil, first_nonpreview = nil;

        for (i = 0; i < n && i < 32; i++) {
            id o = (id)CFArrayGetValueAtIndex((CFArrayRef)outputs, i);
            id oc = bwoutput_consumer(o);
            char nm[64];

            nm[0] = '\\0';
            if (o != NULL) {
                short_description(*(id *)((char *)o + 0x8), nm, sizeof(nm));
            }
            say("hakios: mediaserverd: probe   srcout[%ld] output=%p class=%s name=%s consumer=%p%s\\n", (long)i, o,
                o != NULL ? object_getClassName(o) : "(null)", nm, oc,
                (o != NULL && o == last_source_preview_output) ? " PREVIEW" : "");
            if (o != NULL && o != current && oc == NULL) {
                if (first_free == nil) {
                    first_free = o;
                }
                if (first_nonpreview == nil && o != last_source_preview_output) {
                    first_nonpreview = o;
                }
            }
        }
        if (first_nonpreview != nil) {
            say("hakios: mediaserverd: probe spare source picks non-preview output=%p\\n", first_nonpreview);
            return first_nonpreview;
        }
        if (first_free != nil) {
            say("hakios: mediaserverd: probe spare source only free output is preview=%p\\n", first_free);
            return first_free;
        }
    }
    return nil;'''
if 'srcout[%ld] output=%p class=%s name=%s' not in s:
    if old_loop not in s:
        raise SystemExit('fix_349: spare source loop anchor missing')
    s = s.replace(old_loop, new_loop, 1)

open(p, 'w').write(s)
print('fix_349 ok')
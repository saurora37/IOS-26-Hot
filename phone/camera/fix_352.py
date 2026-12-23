#!/usr/bin/env python3
p = 'src/inject_media.c'
s = open(p).read()

marker = 'probe MTLCreateSystemDefaultDevice fn='
if marker not in s:
    anchor = '''static unsigned preview_init_said, preview_add_said, preview_lookup_said;

static void
dump_preview_raw(id p)'''
    if anchor not in s:
        raise SystemExit('fix_352: preview probe anchor missing')
    block = '''static unsigned preview_init_said, preview_add_said, preview_lookup_said;

static void
probe_metal_once(void)
{
    static bool done;
    SEL sel;
    int count, i, matched = 0;
    Class *classes;
    id (*create_device)(void);
    id dev;

    if (done) {
        return;
    }
    done = true;
    sel = sel_registerName("metalDevice");
    count = objc_getClassList(NULL, 0);
    if (count > 0) {
        classes = (Class *)malloc((size_t)count * sizeof(Class));
        if (classes != NULL) {
            count = objc_getClassList(classes, count);
            for (i = 0; i < count; i++) {
                if (class_getClassMethod(classes[i], sel) != NULL) {
                    id d = ((id (*)(id, SEL))objc_msgSend)((id)classes[i], sel);
                    say("hakios: mediaserverd: probe metalDevice cls=%s -> %p class=%s\\n",
                        class_getName(classes[i]), d, d != nil ? object_getClassName(d) : "nil");
                    matched++;
                }
            }
            free(classes);
        }
    }
    create_device = (id (*)(void))dlsym(RTLD_DEFAULT, "MTLCreateSystemDefaultDevice");
    dev = create_device != NULL ? create_device() : nil;
    say("hakios: mediaserverd: probe MTLCreateSystemDefaultDevice fn=%p -> %p class=%s (matched=%d)\\n",
        (void *)create_device, dev, dev != nil ? object_getClassName(dev) : "nil", matched);
}

static void
dump_preview_raw(id p)'''
    s = s.replace(anchor, block, 1)

call_anchor = '''    char b1[64], b2[64], b3[64];

    if (preview_init_said < 2) {'''
if 'probe_metal_once();' not in s.split('hook_preview_init', 1)[1][:500]:
    if call_anchor not in s:
        raise SystemExit('fix_352: preview init call anchor missing')
    s = s.replace(call_anchor, '''    char b1[64], b2[64], b3[64];

    probe_metal_once();
    if (preview_init_said < 2) {''', 1)
open(p, 'w').write(s)
#!/usr/bin/env python3
p = 'src/inject_media.c'
s = open(p).read()

# 1. remember the last preview sink pipeline added to the session
old_add = '''static void
hook_preview_add(id self, SEL selector, id pipeline)
{
    char b1[64], b2[64];
'''
new_add = '''static id last_added_preview;

static void
hook_preview_add(id self, SEL selector, id pipeline)
{
    char b1[256], b2[64];

    if (pipeline != NULL) {
        last_added_preview = pipeline;
    }
'''
if 'static id last_added_preview;' not in s:
    if old_add not in s:
        raise SystemExit('fix_351: addPreview anchor missing')
    s = s.replace(old_add, new_add, 1)

# 2. lookupPreview fallback: if the pipeline's sourceID/sourceDeviceType were never populated,
#    bind them on the first lookup instead of returning nil (which leaves BWGraph connect output=0x0)
old_lookup = '''static id
hook_preview_lookup(id self, SEL selector, id source_id, int device_type)
{
    id result;
    char b1[64];

    result = original_preview_lookup != NULL ?
        ((id (*)(id, SEL, id, int))original_preview_lookup)(self, selector, source_id, device_type) : nil;
    if (preview_lookup_said < 12) {
        preview_lookup_said++;
        say("hakios: mediaserverd: probe lookupPreview self=%p srcID=%s srcDev=%d -> %p\\n", self,
            preview_probe_desc(source_id, b1, sizeof(b1)), device_type, result);
    }
    return result;
}'''
new_lookup = '''static id
hook_preview_lookup(id self, SEL selector, id source_id, int device_type)
{
    id result;
    char b1[256];

    result = original_preview_lookup != NULL ?
        ((id (*)(id, SEL, id, int))original_preview_lookup)(self, selector, source_id, device_type) : nil;
    if (result == nil && last_added_preview != nil) {
        result = last_added_preview;
        if (result != nil) {
            *(id *)((char *)result + 0xf0) = source_id;
            *(int *)((char *)result + 0xf8) = device_type;
        }
        if (preview_lookup_said < 24) {
            say("hakios: mediaserverd: probe lookupPreview FALLBACK self=%p srcID=%s srcDev=%d -> %p (bound ivars)\\n",
                self, preview_probe_desc(source_id, b1, sizeof(b1)), device_type, result);
        }
    } else if (preview_lookup_said < 12) {
        preview_lookup_said++;
        say("hakios: mediaserverd: probe lookupPreview self=%p srcID=%s srcDev=%d -> %p\\n", self,
            preview_probe_desc(source_id, b1, sizeof(b1)), device_type, result);
    }
    return result;
}'''
if 'lookupPreview FALLBACK' not in s:
    if old_lookup not in s:
        raise SystemExit('fix_351: lookupPreview anchor missing')
    s = s.replace(old_lookup, new_lookup, 1)

open(p, 'w').write(s)
print('fix_351 ok')
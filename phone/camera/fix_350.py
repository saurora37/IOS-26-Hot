#!/usr/bin/env python3
p = 'src/inject_media.c'
s = open(p).read()

old = '''        if (first_nonpreview != nil) {
            say("hakios: mediaserverd: probe spare source picks non-preview output=%p\\n", first_nonpreview);
            return first_nonpreview;
        }
        if (first_free != nil) {
            say("hakios: mediaserverd: probe spare source only free output is preview=%p\\n", first_free);
            return first_free;
        }'''
new = '''        if (first_free != nil && first_free == last_source_preview_output) {
            say("hakios: mediaserverd: probe spare source picks preview output=%p\\n", first_free);
            return first_free;
        }
        if (first_free != nil) {
            say("hakios: mediaserverd: probe spare source picks first free output=%p\\n", first_free);
            return first_free;
        }'''
if old in s:
    s = s.replace(old, new, 1)
elif 'spare source picks preview output' not in s:
    raise SystemExit('fix_350: spare selection anchor missing')

open(p, 'w').write(s)
print('fix_350 ok')
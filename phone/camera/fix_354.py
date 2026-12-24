#!/usr/bin/env python3
# fix_354: preview fps optimization - skip PrimaryScaler CPU render when
# SecondaryScaler is already feeding the Camera preview sink.
p = 'src/camera_device.c'
s = open(p).read()
if 'skipping PrimaryScaler' in s:
    raise SystemExit(0)

anchor = '''\t\tpthread_mutex_lock(&s->lock);
\t\tuint64_t lock_acquired = mach_absolute_time();
\t\tfor (int i = 0; s->graph_running && i < OUTPUTS; i++) {'''
new_anchor = '''\t\tpthread_mutex_lock(&s->lock);
\t\tuint64_t lock_acquired = mach_absolute_time();
\t\t/* Preview sink is fed by SecondaryScaler; rendering PrimaryScaler too doubles CPU */
\t\tbool preview_secondary = s->out[1].handler != NULL && s->out[1].config != NULL && s->out[1].enabled;
\t\tfor (int i = 0; s->graph_running && i < OUTPUTS; i++) {'''
if anchor not in s:
    raise SystemExit('fix_354: lock loop anchor missing')
s = s.replace(anchor, new_anchor, 1)

anchor2 = '''\t\t\tif (still && s->stills_wanted == 0) {
\t\t\t\tcontinue;
\t\t\t}
\t\t\tdeliver(s, out, &isp, f, raw, metadata);'''
new_anchor2 = '''\t\t\tif (still && s->stills_wanted == 0) {
\t\t\t\tcontinue;
\t\t\t}
\t\t\tif (i == 0 && preview_secondary) {
\t\t\t\tstatic bool said_skip_primary;
\t\t\t\tif (!said_skip_primary) {
\t\t\t\t\tsaid_skip_primary = true;
\t\t\t\t\tsay("Raphael fps: skipping PrimaryScaler while SecondaryScaler preview is active");
\t\t\t\t}
\t\t\t\tcontinue;
\t\t\t}
\t\t\tdeliver(s, out, &isp, f, raw, metadata);'''
if anchor2 not in s:
    raise SystemExit('fix_354: deliver anchor missing')
s = s.replace(anchor2, new_anchor2, 1)
open(p, 'w').write(s)
print('fix_354 applied')
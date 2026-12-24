#!/usr/bin/env python3
# fix_360: give the still coordinator the number of frames it asks for.
# iOS 26's StillImageCaptureNow carries UnifiedBracketedCaptureParams (4
# frames' settings) plus PreBracketFrameCaptureParams (one pre-bracket
# frame); BWUBNode waits for all five before processing the photograph.
# Number each frame as guacamole does (pre-bracket frame sequence 0 with
# PreBracketingFrame=true, then 1..N).
p = 'src/camera_device.c'
s = open(p).read()
if 'fix_360: frames of the photograph' in s:
    raise SystemExit(0)

old = """\tunsigned        still_seq;      /* fix_359: next still's BracketedCaptureSequenceNumber */
"""
new = """\tunsigned        still_seq;      /* fix_359: next still's BracketedCaptureSequenceNumber */
\tunsigned        still_index;    /* fix_360: frame of the photograph (0..frames-1) */
\tbool            still_pre;      /* fix_360: the photograph begins with a pre-bracket frame */
"""
if old not in s:
    raise SystemExit('fix_360: struct anchor missing')
s = s.replace(old, new, 1)

old = """\t\tpthread_mutex_lock(&s->lock);
\t\tif (s->stills_wanted == 0) {
\t\t\ts->still_seq = 0;
\t\t}
\t\ts->stills_wanted++;
\t\tpthread_mutex_unlock(&s->lock);
\t\t{
\t\t\tstatic unsigned said_settings;"""
new = """\t\t{
\t\t\tstatic unsigned said_settings;"""
if old not in s:
    raise SystemExit('fix_360: pre-lock anchor missing')
s = s.replace(old, new, 1)

old = """\t\tsay_once("stream: a photograph asked for", key, value);
\t\treturn 0;
\t}
\tif (key_is(key, "VideoOutputsColorInfo")) {"""
new = """\t\t{
\t\t\t/* fix_360: frames of the photograph */
\t\t\tunsigned frames = 1;
\t\t\tCFDictionaryRef settings = value != NULL && CFGetTypeID(value) == CFDictionaryGetTypeID() ?
\t\t\t    (CFDictionaryRef)value : NULL;
\t\t\tCFDictionaryRef overrides = settings != NULL ?
\t\t\t    CFDictionaryGetValue(settings, CFSTR("BracketedCaptureOverrides")) : NULL;
\t\t\tCFTypeRef ub = settings != NULL ?
\t\t\t    CFDictionaryGetValue(settings, CFSTR("UnifiedBracketedCaptureParams")) : NULL;
\t\t\tCFTypeRef pre = settings != NULL ?
\t\t\t    CFDictionaryGetValue(settings, CFSTR("PreBracketFrameCaptureParams")) : NULL;
\t\t\tunsigned n_ub = ub != NULL && CFGetTypeID(ub) == CFArrayGetTypeID() ? (unsigned)CFArrayGetCount((CFArrayRef)ub) : 0;

\t\t\tif (overrides != NULL && CFGetTypeID(overrides) == CFDictionaryGetTypeID()) {
\t\t\t\tCFIndex on = CFDictionaryGetCount(overrides);
\t\t\t\tconst void **ok = calloc((size_t)(on > 0 ? on : 1), sizeof(*ok));
\t\t\t\tconst void **ov = calloc((size_t)(on > 0 ? on : 1), sizeof(*ov));

\t\t\t\tif (ok != NULL && ov != NULL) {
\t\t\t\t\tCFDictionaryGetKeysAndValues(overrides, ok, ov);
\t\t\t\t\tfor (CFIndex j = 0; j < on; j++) {
\t\t\t\t\t\tif (ov[j] != NULL && CFGetTypeID(ov[j]) == CFArrayGetTypeID() &&
\t\t\t\t\t\t    !CFEqual(ok[j], CFSTR("AFWindowParams")) &&
\t\t\t\t\t\t    CFArrayGetCount((CFArrayRef)ov[j]) > (CFIndex)frames &&
\t\t\t\t\t\t    CFArrayGetCount((CFArrayRef)ov[j]) <= 16) {
\t\t\t\t\t\t\tframes = (unsigned)CFArrayGetCount((CFArrayRef)ov[j]);
\t\t\t\t\t\t}
\t\t\t\t\t}
\t\t\t\t}
\t\t\t\tfree(ok);
\t\t\t\tfree(ov);
\t\t\t}
\t\t\tif (n_ub + (pre != NULL ? 1 : 0) > frames && n_ub + (pre != NULL ? 1 : 0) <= 16) {
\t\t\t\tframes = n_ub + (pre != NULL ? 1 : 0);
\t\t\t}
\t\t\tpthread_mutex_lock(&s->lock);
\t\t\tif (s->stills_wanted == 0) {
\t\t\t\ts->still_index = 0;
\t\t\t\ts->still_pre = pre != NULL;
\t\t\t}
\t\t\ts->stills_wanted += frames;
\t\t\tpthread_mutex_unlock(&s->lock);
\t\t\tsay("StillImageCaptureNow: fix_360: the photograph: %u frame%s to give (pre=%d unified=%u)",
\t\t\t    frames, frames == 1 ? "" : "s", pre != NULL, n_ub);
\t\t}
\t\treturn 0;
\t}
\tif (key_is(key, "VideoOutputsColorInfo")) {"""
if old not in s:
    raise SystemExit('fix_360: StillImageCaptureNow end anchor missing')
s = s.replace(old, new, 1)

old = """\ts->still_seq++;
\tn = number_i(s->still_seq);
\tCFDictionarySetValue(m, kseq, n);
\tCFRelease(n);
\tCFDictionarySetValue(m, kpre, kCFBooleanFalse);
"""
new = """\t{
\t\tbool pre = s->still_pre && s->still_index == 0;
\t\tint64_t sequence = s->still_pre ? (int64_t)s->still_index : (int64_t)s->still_index + 1;

\t\ts->still_seq = (unsigned)sequence;
\t\tn = number_i(sequence);
\t\tCFDictionarySetValue(m, kseq, n);
\t\tCFRelease(n);
\t\tCFDictionarySetValue(m, kpre, pre ? kCFBooleanTrue : kCFBooleanFalse);
\t\tsay("StillImage: fix_360: frame %u of the photograph: sequence %lld%s", s->still_index,
\t\t    (long long)sequence, pre ? " (pre-bracket)" : "");
\t}
"""
if old not in s:
    raise SystemExit('fix_360: metadata seq anchor missing')
s = s.replace(old, new, 1)

old = """\tsay("StillImage: fix_359: still metadata seq=%u crop=%s", s->still_seq, kcrop != NULL ? "set" : "no key");
"""
new = """\tif (kcrop == NULL) {
\t\tsay("StillImage: fix_360: no TotalSensorCropRect key");
\t}
"""
if old not in s:
    raise SystemExit('fix_360: metadata tail anchor missing')
s = s.replace(old, new, 1)

old = """\t\t\tif (deliver(s, out, &isp, f, raw, metadata)) {
\t\t\t\tif (still) {
\t\t\t\t\ts->stills_wanted--;
\t\t\t\t\tsay("the photograph is given (%llu so far)", (unsigned long long)++s->stills_given);
\t\t\t\t}
"""
new = """\t\t\tif (deliver(s, out, &isp, f, raw, metadata)) {
\t\t\t\tif (still) {
\t\t\t\t\ts->still_index++;
\t\t\t\t\ts->stills_wanted--;
\t\t\t\t\tsay("the photograph is given (%llu so far, %u still wanted)", (unsigned long long)++s->stills_given,
\t\t\t\t\t    s->stills_wanted);
\t\t\t\t}
"""
if old not in s:
    raise SystemExit('fix_360: worker anchor missing')
s = s.replace(old, new, 1)
open(p, 'w', newline='\n').write(s)
print('fix_360: camera_device applied')
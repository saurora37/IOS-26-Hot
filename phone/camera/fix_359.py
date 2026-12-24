#!/usr/bin/env python3
# fix_359: trace the photograph after the StillImage output delivers it, and
# give it the still metadata the capture pipeline expects (sequence number,
# pre-bracket flag, total sensor crop rect).  The shutter settings are also
# summarised once so we can see whether the coordinator asked for one frame
# or a bracket.
p = 'src/camera_device.c'
s = open(p).read()
if 'fix_359: still metadata' in s:
    raise SystemExit(0)

old = """\tunsigned        stills_wanted;  /* photographs asked for by StillImageCaptureNow, not yet given */
"""
new = """\tunsigned        stills_wanted;  /* photographs asked for by StillImageCaptureNow, not yet given */
\tunsigned        still_seq;      /* fix_359: next still's BracketedCaptureSequenceNumber */
"""
if old not in s:
    raise SystemExit('fix_359: struct stream anchor missing')
s = s.replace(old, new, 1)

old = """\t\tpthread_mutex_lock(&s->lock);
\t\ts->stills_wanted++;
\t\tpthread_mutex_unlock(&s->lock);
\t\tsay_once("stream: a photograph asked for", key, value);
\t\treturn 0;
"""
new = """\t\tpthread_mutex_lock(&s->lock);
\t\tif (s->stills_wanted == 0) {
\t\t\ts->still_seq = 0;
\t\t}
\t\ts->stills_wanted++;
\t\tpthread_mutex_unlock(&s->lock);
\t\t{
\t\t\tstatic unsigned said_settings;

\t\t\tif (said_settings < 3) {
\t\t\t\tchar line[1024];
\t\t\t\tsize_t used = 0;

\t\t\t\tsaid_settings++;
\t\t\t\tif (value == NULL) {
\t\t\t\t\tsay("StillImageCaptureNow: settings nil");
\t\t\t\t} else if (CFGetTypeID(value) == CFDictionaryGetTypeID()) {
\t\t\t\t\tCFIndex n = CFDictionaryGetCount(value), j;
\t\t\t\t\tconst void **ks = calloc((size_t)(n > 0 ? n : 1), sizeof(*ks));
\t\t\t\t\tconst void **vs = calloc((size_t)(n > 0 ? n : 1), sizeof(*vs));

\t\t\t\t\tif (ks != NULL && vs != NULL) {
\t\t\t\t\t\tCFDictionaryGetKeysAndValues(value, ks, vs);
\t\t\t\t\t\tused += (size_t)snprintf(line + used, used < sizeof(line) ? sizeof(line) - used : 0, "dict n=%ld", (long)n);
\t\t\t\t\t\tfor (j = 0; j < n && j < 24 && used + 96 < sizeof(line); j++) {
\t\t\t\t\t\t\tchar kname[96] = "?";
\t\t\t\t\t\t\tCFTypeRef v = vs[j];

\t\t\t\t\t\t\tif (ks[j] != NULL && CFGetTypeID(ks[j]) == CFStringGetTypeID()) {
\t\t\t\t\t\t\t\tCFStringGetCString((CFStringRef)ks[j], kname, sizeof(kname), kCFStringEncodingUTF8);
\t\t\t\t\t\t\t}
\t\t\t\t\t\t\tif (v != NULL && CFGetTypeID(v) == CFArrayGetTypeID()) {
\t\t\t\t\t\t\t\tused += (size_t)snprintf(line + used, sizeof(line) - used, " %s=[%ld]", kname, (long)CFArrayGetCount((CFArrayRef)v));
\t\t\t\t\t\t\t} else if (v != NULL && CFGetTypeID(v) == CFDictionaryGetTypeID()) {
\t\t\t\t\t\t\t\tused += (size_t)snprintf(line + used, sizeof(line) - used, " %s={%ld}", kname, (long)CFDictionaryGetCount((CFDictionaryRef)v));
\t\t\t\t\t\t\t} else if (v != NULL && CFGetTypeID(v) == CFNumberGetTypeID()) {
\t\t\t\t\t\t\t\tlong long num = 0;
\t\t\t\t\t\t\t\tCFNumberGetValue((CFNumberRef)v, kCFNumberLongLongType, &num);
\t\t\t\t\t\t\t\tused += (size_t)snprintf(line + used, sizeof(line) - used, " %s=%lld", kname, num);
\t\t\t\t\t\t\t} else {
\t\t\t\t\t\t\t\tused += (size_t)snprintf(line + used, sizeof(line) - used, " %s", kname);
\t\t\t\t\t\t\t}
\t\t\t\t\t\t}
\t\t\t\t\t\tline[used < sizeof(line) ? used : sizeof(line) - 1] = 0;
\t\t\t\t\t\tsay("StillImageCaptureNow: settings %s", line);
\t\t\t\t\t}
\t\t\t\t\tfree(ks);
\t\t\t\t\tfree(vs);
\t\t\t\t} else {
\t\t\t\t\tsay("StillImageCaptureNow: settings type=%lu", (unsigned long)CFGetTypeID(value));
\t\t\t\t}
\t\t\t}
\t\t}
\t\tsay_once("stream: a photograph asked for", key, value);
\t\treturn 0;
"""
if old not in s:
    raise SystemExit('fix_359: StillImageCaptureNow anchor missing')
s = s.replace(old, new, 1)

# helper before deliver
old = """static bool
deliver(struct stream *s, struct output *out, const struct isp *isp, const struct hakios_camera_frame *f, const uint8_t *raw,
    CFDictionaryRef metadata)
{
"""
new = """/* fix_359: still metadata */
static CFStringRef
still_key(const char *symbol, CFStringRef fallback)
{
\tCFStringRef *k = dlsym(RTLD_DEFAULT, symbol);

\treturn k != NULL && *k != NULL ? *k : fallback;
}

static void
add_still_metadata(struct stream *s, CFMutableDictionaryRef m, uint32_t width, uint32_t height)
{
\tCFStringRef kseq = still_key("kFigCaptureStreamMetadata_BracketedCaptureSequenceNumber",
\t    CFSTR("BracketedCaptureSequenceNumber"));
\tCFStringRef kpre = still_key("kFigCaptureStreamMetadata_PreBracketingFrame", CFSTR("PreBracketingFrame"));
\tCFStringRef kcrop = still_key("kFigCaptureStreamMetadata_TotalSensorCropRect", CFSTR("TotalSensorCropRect"));
\tCFNumberRef n;

\ts->still_seq++;
\tn = number_i(s->still_seq);
\tCFDictionarySetValue(m, kseq, n);
\tCFRelease(n);
\tCFDictionarySetValue(m, kpre, kCFBooleanFalse);
\tif (kcrop != NULL) {
\t\tCFMutableDictionaryRef rect = CFDictionaryCreateMutable(NULL, 4, &kCFTypeDictionaryKeyCallBacks,
\t\t    &kCFTypeDictionaryValueCallBacks);

\t\tn = number_f(0); CFDictionarySetValue(rect, CFSTR("X"), n); CFRelease(n);
\t\tn = number_f(0); CFDictionarySetValue(rect, CFSTR("Y"), n); CFRelease(n);
\t\tn = number_f(width); CFDictionarySetValue(rect, CFSTR("Width"), n); CFRelease(n);
\t\tn = number_f(height); CFDictionarySetValue(rect, CFSTR("Height"), n); CFRelease(n);
\t\tCFDictionarySetValue(m, kcrop, rect);
\t\tCFRelease(rect);
\t}
\tsay("StillImage: fix_359: still metadata seq=%u crop=%s", s->still_seq, kcrop != NULL ? "set" : "no key");
}

static bool
deliver(struct stream *s, struct output *out, const struct isp *isp, const struct hakios_camera_frame *f, const uint8_t *raw,
    CFDictionaryRef metadata)
{
"""
if old not in s:
    raise SystemExit('fix_359: deliver anchor missing')
s = s.replace(old, new, 1)

old = """\tif (metadata != NULL) {
\t\tCFMutableDictionaryRef m = CFDictionaryCreateMutableCopy(NULL, 0, metadata);

\t\tCVBufferSetAttachment(pb, md_attachment, m, kCVAttachmentMode_ShouldPropagate);
\t\tCFRelease(m);
\t}

\tCMTime pts = CMClockMakeHostTimeFromSystemUnits(f->time);
"""
new = """\t{
\t\tCFMutableDictionaryRef m = metadata != NULL ? CFDictionaryCreateMutableCopy(NULL, 0, metadata) : NULL;

\t\tif (m == NULL && still) {
\t\t\tm = (CFMutableDictionaryRef)new_dict();
\t\t}
\t\tif (m != NULL) {
\t\t\tif (still) {
\t\t\t\tadd_still_metadata(s, m, width, height);
\t\t\t}
\t\t\tCVBufferSetAttachment(pb, md_attachment, m, kCVAttachmentMode_ShouldPropagate);
\t\t\tCFRelease(m);
\t\t}
\t}

\tCMTime pts = CMClockMakeHostTimeFromSystemUnits(f->time);
"""
if old not in s:
    raise SystemExit('fix_359: metadata attachment anchor missing')
s = s.replace(old, new, 1)
s = s.replace('\t(void)s;\n\tif (pb == NULL) {', '\t(void)s;\n\tif (pb == NULL) {', 1)
open(p, 'w', newline='\n').write(s)
print('fix_359: camera_device applied')

# ---- inject_media.c: trace big photographs through the capture graph ------
p = 'src/inject_media.c'
s = open(p).read()
if 'fix_359: big picture out' in s:
    raise SystemExit(0)

old = """\t\t\tif (timebase.denom == 0) {
\t\t\t\ttimebase.denom = (unsigned int)-1;
\t\t\t}
\t\t\tsay("%zux%zu", CVPixelBufferGetWidth(image), CVPixelBufferGetHeight(image), (double)(mach_absolute_time() - began)..."""
# locate the encoder entry branch by exact snippet from upstream file
marker = """\t\tif (began != 0) {
\t\t\tif (timebase.denom == 0) {
\t\t\t\ttimebase.denom = (unsigned int)-1;
\t\t\t}
\t\t\t(void)timebase;"""
if marker not in s:
    # fall back to simpler anchor around the if (timebase.denom == 0) block in time_photo_encoder
    anchor = """\tif (is_node(((id (*)(id, SEL))objc_msgSend)(output, sel_registerName("node")), "BWPhotoEncoderNode")) {
"""
    if anchor not in s:
        raise SystemExit('fix_359: encoder branch anchor missing')
    # insert entry log in the second branch after began = mach_absolute_time();
    a2 = """\tif (input != nil && is_node(((id (*)(id, SEL))objc_msgSend)(input, sel_registerName("node")), "BWPhotoEncoderNode")) {
\t\tbegan = mach_absolute_time();
\t}
"""
    b2 = """\tif (input != nil && is_node(((id (*)(id, SEL))objc_msgSend)(input, sel_registerName("node")), "BWPhotoEncoderNode")) {
\t\tbegan = mach_absolute_time();
\t\tsay("hakios: mediaserverd: a photograph enters the photo encoder (%zux%zu)\\n", CVPixelBufferGetWidth(image),
\t\t    CVPixelBufferGetHeight(image));
\t}
"""
    if a2 not in s:
        raise SystemExit('fix_359: encoder enter anchor missing')
    s = s.replace(a2, b2, 1)

old = """\tif (sample_buffer == NULL) {
\t\tif (!said) {
\t\t\tsaid = true;
\t\t\tsay("hakios: mediaserverd: a node's output was given no sample buffer (the silent audio source's): not passed on\\n");
\t\t}
\t\treturn;
\t}
\ttime_photo_encoder(self, sample_buffer);
"""
new = """\tif (sample_buffer == NULL) {
\t\tif (!said) {
\t\t\tsaid = true;
\t\t\tsay("hakios: mediaserverd: a node's output was given no sample buffer (the silent audio source's): not passed on\\n");
\t\t}
\t\treturn;
\t}
\t{
\t\tstatic unsigned big_said;
\t\tCVImageBufferRef image = CMSampleBufferGetImageBuffer(sample_buffer);

\t\tif (image != NULL && CVPixelBufferGetWidth(image) >= 2000 && big_said < 80) {
\t\t\tid node = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("node"));
\t\t\tbig_said++;
\t\t\tsay("hakios: mediaserverd: fix_359: big picture out of %s (%zux%zu) out=%p #%u\\n",
\t\t\t    node != NULL ? object_getClassName(node) : "(nil)", CVPixelBufferGetWidth(image),
\t\t\t    CVPixelBufferGetHeight(image), self, big_said);
\t\t}
\t}
\ttime_photo_encoder(self, sample_buffer);
"""
if old not in s:
    raise SystemExit('fix_359: emit_sample_buffer anchor missing')
s = s.replace(old, new, 1)
open(p, 'w', newline='\n').write(s)
print('fix_359: inject_media applied')
#!/usr/bin/env python3
# fix_363: find out why BWPhotoEncoderNode takes the photograph and hands nothing on.
# Dump BWPhotoEncoderNode / BWPhotoEncoderController methods + ivars, log the sample buffer's
# attachments (keys only) and pixel format at encoder entry, hook encoder handleNodeError:forInput:,
# and watch the final BWStillImageSampleBufferSinkNode render.
p = 'src/inject_media.c'
s = open(p).read()
if 'fix363_say_attachments' not in s:
    old = """static void
fix361_encoder_render(id self, SEL selector, void *sample_buffer, id input)
{
\tstatic unsigned count;
\tunsigned n = ++count;

\tif (n <= 40) fix361_say_render("BWPhotoEncoderNode", "enter", self, n, sample_buffer);
\tif (fix361_encoder_original != NULL) {
\t\t((void (*)(id, SEL, void *, id))fix361_encoder_original)(self, selector, sample_buffer, input);
\t}
\tif (n <= 40) fix361_say_render("BWPhotoEncoderNode", "exit", self, n, sample_buffer);
}
"""
    new = """static void
fix363_say_dict_keys(const char *tag, CFDictionaryRef dict, unsigned max)
{
\tstatic unsigned said;
\tunsigned count, i = 0;
\tconst void **keys;

\tif (dict == NULL || CFGetTypeID(dict) != CFDictionaryGetTypeID() || said >= 3) {
\t\treturn;
\t}
\tsaid++;
\tcount = (unsigned)CFDictionaryGetCount(dict);
\tkeys = malloc(sizeof(*keys) * (count > max ? max : count));
\tif (keys == NULL) {
\t\treturn;
\t}
\tCFDictionaryGetKeysAndValues(dict, keys, NULL);
\tsay("hakios: mediaserverd: fix_363: %s has %u keys:", tag, count);
\tfor (i = 0; i < count && i < max; i++) {
\t\tchar key[96] = "?";
\t\tif (keys[i] != NULL && CFGetTypeID(keys[i]) == CFStringGetTypeID()) {
\t\t\tCFStringGetCString((CFStringRef)keys[i], key, sizeof(key), kCFStringEncodingUTF8);
\t\t}
\t\tsay(" %s", key);
\t}
\tsay("\\n");
\tfree(keys);
}

static void
fix363_say_attachments(void *sample_buffer)
{
\tstatic unsigned said;
\tCFStringRef *md_key = dlsym(RTLD_DEFAULT, "kFigCaptureSampleBufferAttachmentKey_MetadataDictionary");
\tCFDictionaryRef metadata;
\tCFDictionaryRef *(*copy_attachments)(CFAllocatorRef, CMSampleBufferRef, int) =
\t    dlsym(RTLD_DEFAULT, "CMCopyDictionaryOfAttachments");
\tCVImageBufferRef image = sample_buffer != NULL ? CMSampleBufferGetImageBuffer((CMSampleBufferRef)sample_buffer) : NULL;
\tunsigned fourcc = image != NULL ? CVPixelBufferGetPixelFormatType(image) : 0;
\tchar tag[160];

\tif (said >= 4) {
\t\treturn;
\t}
\tsaid++;
\tsay("hakios: mediaserverd: fix_363: encoder input #%u fmt=%c%c%c%c %zux%zu sb=%p\\n", said,
\t    (fourcc >> 24) & 0xff, (fourcc >> 16) & 0xff, (fourcc >> 8) & 0xff, fourcc & 0xff,
\t    image != NULL ? CVPixelBufferGetWidth(image) : 0, image != NULL ? CVPixelBufferGetHeight(image) : 0,
\t    sample_buffer);
\tif (copy_attachments != NULL && sample_buffer != NULL) {
\t\tCFDictionaryRef att = copy_attachments(NULL, (CMSampleBufferRef)sample_buffer, 1);
\t\tsnprintf(tag, sizeof(tag), "sample buffer attachments");
\t\tfix363_say_dict_keys(tag, att, 32);
\t\tif (att != NULL) CFRelease(att);
\t}
\tif (sample_buffer != NULL && md_key != NULL && *md_key != NULL) {
\t\tmetadata = CMGetAttachment((CMSampleBufferRef)sample_buffer, *md_key, NULL);
\t\tsnprintf(tag, sizeof(tag), "metadata dictionary");
\t\tfix363_say_dict_keys(tag, metadata, 64);
\t}
\t{
\t\tCFStringRef keys[] = { CFSTR("StillImageCaptureFrameMetadata"), CFSTR("StillImageCaptureSettings"),
\t\t    CFSTR("StillImageCaptureFrameFlags"), CFSTR("StillImageCaptureType"),
\t\t    CFSTR("kFigCaptureSampleBufferAttachmentKey_StillImageCaptureFrameMetadata") };
\t\tunsigned j;
\t\tfor (j = 0; j < sizeof(keys) / sizeof(keys[0]); j++) {
\t\t\tCFTypeRef v = sample_buffer != NULL ? CMGetAttachment((CMSampleBufferRef)sample_buffer, keys[j], NULL) : NULL;
\t\t\tsay("hakios: mediaserverd: fix_363: encoder attachment %s=%s\\n", j == 0 ? "StillImageCaptureFrameMetadata" :
\t\t\t    j == 1 ? "StillImageCaptureSettings" : j == 2 ? "StillImageCaptureFrameFlags" :
\t\t\t    j == 3 ? "StillImageCaptureType" : "kFig...FrameMetadata", v != NULL ? "yes" : "no");
\t\t}
\t}
}

static void
fix361_encoder_render(id self, SEL selector, void *sample_buffer, id input)
{
\tstatic unsigned count;
\tunsigned n = ++count;

\tif (n <= 40) fix361_say_render("BWPhotoEncoderNode", "enter", self, n, sample_buffer);
\tfix363_say_attachments(sample_buffer);
\tif (fix361_encoder_original != NULL) {
\t\t((void (*)(id, SEL, void *, id))fix361_encoder_original)(self, selector, sample_buffer, input);
\t}
\tif (n <= 40) fix361_say_render("BWPhotoEncoderNode", "exit", self, n, sample_buffer);
}

static IMP fix363_encoder_error_original;

static void
fix363_encoder_error(id self, SEL selector, id error, id input)
{
\tlong code = 0;
\tconst char *domain = "?", *desc = "?";
\tstatic unsigned said;

\tif (error != nil) {
\t\tid dom = ((id (*)(id, SEL))objc_msgSend)(error, sel_registerName("domain"));
\t\tid ds = ((id (*)(id, SEL))objc_msgSend)(error, sel_registerName("localizedDescription"));
\t\tconst char *p;
\t\tcode = ((long (*)(id, SEL))objc_msgSend)(error, sel_registerName("code"));
\t\tp = dom != nil ? ((const char *(*)(id, SEL))objc_msgSend)(dom, sel_registerName("UTF8String")) : NULL;
\t\tif (p != NULL) domain = p;
\t\tp = ds != nil ? ((const char *(*)(id, SEL))objc_msgSend)(ds, sel_registerName("UTF8String")) : NULL;
\t\tif (p != NULL) desc = p;
\t}
\tif (said < 8) {
\t\tsaid++;
\t\tsay("hakios: mediaserverd: fix_363: BWPhotoEncoderNode handleNodeError %s code=%ld (%s) input=%p\\n",
\t\t    domain, code, desc, input);
\t}
\tif (fix363_encoder_error_original != NULL) {
\t\t((void (*)(id, SEL, id, id))fix363_encoder_error_original)(self, selector, error, input);
\t}
}

static void
fix363_sink_render(id self, SEL selector, void *sample_buffer, id input)
{
\tstatic unsigned count;
\tunsigned n = ++count;

\tif (n <= 40) fix361_say_render("BWStillImageSampleBufferSinkNode", "enter", self, n, sample_buffer);
\tif (fix363_sink_original != NULL) {
\t\t((void (*)(id, SEL, void *, id))fix363_sink_original)(self, selector, sample_buffer, input);
\t}
\tif (n <= 40) fix361_say_render("BWStillImageSampleBufferSinkNode", "exit", self, n, sample_buffer);
}
"""
    if old not in s:
        raise SystemExit('fix_363: encoder render anchor missing')
    s = s.replace(old, new, 1)

    old = """/* fix_361: look inside BWUBNode: list its methods and log its render call; same for filter/encoder */
static IMP fix361_bwub_original, fix361_filter_original, fix361_encoder_original, fix361_meteor_original;
"""
    new = """/* fix_361: look inside BWUBNode: list its methods and log its render call; same for filter/encoder */
static IMP fix361_bwub_original, fix361_filter_original, fix361_encoder_original, fix361_meteor_original;
static IMP fix363_sink_original;
"""
    if old not in s:
        raise SystemExit('fix_363: IMP decl anchor missing')
    s = s.replace(old, new, 1)

    old = """\tfor (i = 0; methods != NULL && i < count && i < 80; i++) {
\t\tsay("hakios: mediaserverd: fix_361:   %s %s\\n", name, sel_getName(method_getName(methods[i])));
\t}
"""
    new = """\tfor (i = 0; methods != NULL && i < count && i < 140; i++) {
\t\tsay("hakios: mediaserverd: fix_361:   %s %s\\n", name, sel_getName(method_getName(methods[i])));
\t}
"""
    if old not in s:
        raise SystemExit('fix_363: say_methods loop anchor missing')
    s = s.replace(old, new, 1)

    old = """\tenc = objc_getClass("BWPhotoEncoderNode");
\tif (enc != Nil) {
\t\tfix361_hook_render(enc, "BWPhotoEncoderNode", &fix361_encoder_original, (IMP)fix361_encoder_render);
\t}
\t{
\t\tClass hr = objc_getClass("BWMeteorHeadroomNode");
\t\tif (hr != Nil) {
\t\t\tfix361_hook_render(hr, "BWMeteorHeadroomNode", &fix361_meteor_original, (IMP)fix361_meteor_render);
\t\t}
\t}
}
"""
    new = """\tenc = objc_getClass("BWPhotoEncoderNode");
\tif (enc != Nil) {
\t\tfix361_hook_render(enc, "BWPhotoEncoderNode", &fix361_encoder_original, (IMP)fix361_encoder_render);
\t\tfix361_say_methods("BWPhotoEncoderNode", enc);
\t\t{
\t\t\tSEL esel = sel_registerName("handleNodeError:forInput:");
\t\t\tMethod em = class_getInstanceMethod(enc, esel);
\t\t\tif (em != NULL) {
\t\t\t\tfix363_encoder_error_original = method_getImplementation(em);
\t\t\t\tclass_replaceMethod(enc, esel, (IMP)fix363_encoder_error, method_getTypeEncoding(em));
\t\t\t\tsay("hakios: mediaserverd: fix_363: BWPhotoEncoderNode handleNodeError replaced original=%p\\n",
\t\t\t\t    fix363_encoder_error_original);
\t\t\t}
\t\t}
\t}
\t{
\t\tClass hr = objc_getClass("BWMeteorHeadroomNode");
\t\tif (hr != Nil) {
\t\t\tfix361_hook_render(hr, "BWMeteorHeadroomNode", &fix361_meteor_original, (IMP)fix361_meteor_render);
\t\t}
\t}
\t{
\t\tClass ctrl = objc_getClass("BWPhotoEncoderController");
\t\tif (ctrl != Nil) {
\t\t\tfix361_say_methods("BWPhotoEncoderController", ctrl);
\t\t}
\t}
\t{
\t\tClass sink = objc_getClass("BWStillImageSampleBufferSinkNode");
\t\tif (sink != Nil) {
\t\t\tfix361_hook_render(sink, "BWStillImageSampleBufferSinkNode", &fix363_sink_original, (IMP)fix363_sink_render);
\t\t}
\t}
}
"""
    if old not in s:
        raise SystemExit('fix_363: install_bw_diag anchor missing')
    s = s.replace(old, new, 1)
    open(p, 'w', newline='\n').write(s)
    print('fix_363: inject_media applied')
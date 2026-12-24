#!/usr/bin/env python3
# fix_362: BWUBNode's original renderSampleBuffer:forInput: returns at once and never emits
# (its processor controller does not deliver a photograph). Bypass it: hand the pre-bracket
# frame (sequence 0 / PreBracketingFrame) straight to BWUBNode's output so the rest of the
# still pipeline (filter, headroom, encoder) gets a photograph to encode.
p = 'src/inject_media.c'
s = open(p).read()
if 'fix_362: BWUBNode bypass' not in s:
    old = """static void
fix361_bwub_render(id self, SEL selector, void *sample_buffer, id input)
{
\tstatic unsigned count;
\tunsigned n = ++count;

\tif (n <= 40) fix361_say_render("BWUBNode", "enter", self, n, sample_buffer);
\tif (fix361_bwub_original != NULL) {
\t\t((void (*)(id, SEL, void *, id))fix361_bwub_original)(self, selector, sample_buffer, input);
\t}
\tif (n <= 40) fix361_say_render("BWUBNode", "exit", self, n, sample_buffer);
}
"""
    new = """static void
fix361_bwub_render(id self, SEL selector, void *sample_buffer, id input)
{
\tstatic unsigned count, sent;
\tunsigned n = ++count;
\tCFDictionaryRef metadata = NULL;
\tCFStringRef *md_key = dlsym(RTLD_DEFAULT, "kFigCaptureSampleBufferAttachmentKey_MetadataDictionary");
\tCFStringRef *seq_key = dlsym(RTLD_DEFAULT, "kFigCaptureStreamMetadata_BracketedCaptureSequenceNumber");
\tCFStringRef *pre_key = dlsym(RTLD_DEFAULT, "kFigCaptureStreamMetadata_PreBracketingFrame");
\tlong long seq = -1;
\tbool have_seq = false, pre = false, forward = false;
\tid output;

\t(void)selector;
\t(void)input;
\tif (sample_buffer != NULL && md_key != NULL && *md_key != NULL) {
\t\tmetadata = CMGetAttachment((CMSampleBufferRef)sample_buffer, *md_key, NULL);
\t}
\tif (metadata != NULL && CFGetTypeID(metadata) == CFDictionaryGetTypeID()) {
\t\tCFTypeRef sv = CFDictionaryGetValue(metadata, seq_key != NULL && *seq_key != NULL ? *seq_key : CFSTR("BracketedCaptureSequenceNumber"));
\t\tCFTypeRef pv = CFDictionaryGetValue(metadata, pre_key != NULL && *pre_key != NULL ? *pre_key : CFSTR("PreBracketingFrame"));

\t\tif (sv != NULL && CFGetTypeID(sv) == CFNumberGetTypeID()) {
\t\t\thave_seq = true;
\t\t\tCFNumberGetValue((CFNumberRef)sv, kCFNumberLongLongType, &seq);
\t\t}
\t\tif (pv != NULL && CFGetTypeID(pv) == CFBooleanGetTypeID()) {
\t\t\tpre = CFBooleanGetValue((CFBooleanRef)pv);
\t\t}
\t}
\tif (!have_seq || pre || seq == 0) {
\t\tforward = true;         /* the pre-bracket frame, or no numbering to go by */
\t}
\tif (forward) {
\t\tsent++;
\t\tif (n <= 40) {
\t\t\tsay("hakios: mediaserverd: fix_362: BWUBNode bypass #%u forwards seq=%lld pre=%d meta=%s sent=%u\\n",
\t\t\t    n, seq, pre ? 1 : 0, metadata != NULL ? "yes" : "no", sent);
\t\t}
\t\toutput = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("output"));
\t\tif (output != NULL) {
\t\t\t((void (*)(id, SEL, void *))objc_msgSend)(output, sel_registerName("emitSampleBuffer:"), sample_buffer);
\t\t} else {
\t\t\tsay("hakios: mediaserverd: fix_362: BWUBNode bypass output is nil\\n");
\t\t}
\t} else if (n <= 40) {
\t\tsay("hakios: mediaserverd: fix_362: BWUBNode bypass #%u skips seq=%lld pre=%d meta=%s\\n",
\t\t    n, seq, pre ? 1 : 0, metadata != NULL ? "yes" : "no");
\t}
}
"""
    if old not in s:
        raise SystemExit('fix_362: fix361 bwub render anchor missing')
    s = s.replace(old, new, 1)

    old = """/* fix_361: look inside BWUBNode: list its methods and log its render call; same for filter/encoder */
static IMP fix361_bwub_original, fix361_filter_original, fix361_encoder_original;
"""
    new = """/* fix_361: look inside BWUBNode: list its methods and log its render call; same for filter/encoder */
static IMP fix361_bwub_original, fix361_filter_original, fix361_encoder_original, fix361_meteor_original;
"""
    if old not in s:
        raise SystemExit('fix_362: original IMP decl anchor missing')
    s = s.replace(old, new, 1)

    old = """static void
fix361_say_methods(const char *name, Class cls)
"""
    new = """static void
fix361_meteor_render(id self, SEL selector, void *sample_buffer, id input)
{
\tstatic unsigned count;
\tunsigned n = ++count;

\tif (n <= 40) fix361_say_render("BWMeteorHeadroomNode", "enter", self, n, sample_buffer);
\tif (fix361_meteor_original != NULL) {
\t\t((void (*)(id, SEL, void *, id))fix361_meteor_original)(self, selector, sample_buffer, input);
\t}
\tif (n <= 40) fix361_say_render("BWMeteorHeadroomNode", "exit", self, n, sample_buffer);
}

static void
fix361_say_methods(const char *name, Class cls)
"""
    if old not in s:
        raise SystemExit('fix_362: say_methods anchor missing')
    s = s.replace(old, new, 1)

    old = """\tenc = objc_getClass("BWPhotoEncoderNode");
\tif (enc != Nil) {
\t\tfix361_hook_render(enc, "BWPhotoEncoderNode", &fix361_encoder_original, (IMP)fix361_encoder_render);
\t}
}
"""
    new = """\tenc = objc_getClass("BWPhotoEncoderNode");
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
    if old not in s:
        raise SystemExit('fix_362: install_bw_diag tail anchor missing')
    s = s.replace(old, new, 1)
    open(p, 'w', newline='\n').write(s)
    print('fix_362: inject_media applied')
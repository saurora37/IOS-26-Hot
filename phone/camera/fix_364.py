#!/usr/bin/env python3
# fix_364: watch the photo encoder's async side.
# fix_363 proved BWPhotoEncoderNode is entered and returns, but nothing comes out.
# Hook the encoder node's processor-controller delegate callbacks and the controller's
# process/_processSbuf/input entry points so we can see whether the controller runs at all
# and, if it finishes, what error it reports.
p = 'src/inject_media.c'
s = open(p).read()
if 'fix364_delegate_sbuf' not in s:
    anchor = """static void
fix361_say_methods(const char *name, Class cls)
"""
    new = """static IMP fix364_delegate_sbuf, fix364_delegate_input, fix364_delegate_buffer;
static IMP fix364_ctrl_process, fix364_ctrl_process_sbuf;
static IMP fix364_ctrl_new_input, fix364_ctrl_cancel, fix364_ctrl_reset;

static const char *
fix364_err_text(id error, long *code_out, const char **domain_out)
{
\tstatic char text[320];
\tlong code = 0;
\tconst char *domain = "?", *desc = "(nil)";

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
\tif (code_out != NULL) *code_out = code;
\tif (domain_out != NULL) *domain_out = domain;
\tsnprintf(text, sizeof(text), "%s code=%ld (%s)", domain, code, desc);
\treturn text;
}

static void
fix364_delegate_sbuf_fn(id self, SEL selector, id controller, void *sample_buffer, int type, id input, id error)
{
\tstatic unsigned said;
\tunsigned n = ++said;
\tCVImageBufferRef image = sample_buffer != NULL ? CMSampleBufferGetImageBuffer((CMSampleBufferRef)sample_buffer) : NULL;
\tunsigned fourcc = image != NULL ? CVPixelBufferGetPixelFormatType(image) : 0;

\tif (n <= 16) {
\t\tconst char *et = fix364_err_text(error, NULL, NULL);
\t\tsay("hakios: mediaserverd: fix_364: encoder delegate finish #%u controller=%p sbuf=%p fmt=%c%c%c%c %zux%zu type=%d input=%p err=%s\\n",
\t\t    n, controller, sample_buffer, (fourcc >> 24) & 0xff, (fourcc >> 16) & 0xff, (fourcc >> 8) & 0xff,
\t\t    fourcc & 0xff, image != NULL ? CVPixelBufferGetWidth(image) : 0,
\t\t    image != NULL ? CVPixelBufferGetHeight(image) : 0, type, input, et);
\t}
\tif (fix364_delegate_sbuf != NULL) {
\t\t((void (*)(id, SEL, id, void *, int, id, id))fix364_delegate_sbuf)(self, selector, controller, sample_buffer, type, input, error);
\t}
}

static void
fix364_delegate_input_fn(id self, SEL selector, id controller, id error)
{
\tstatic unsigned said;
\tunsigned n = ++said;

\tif (n <= 16) {
\t\tsay("hakios: mediaserverd: fix_364: encoder delegate input-done #%u controller=%p err=%s\\n",
\t\t    n, controller, fix364_err_text(error, NULL, NULL));
\t}
\tif (fix364_delegate_input != NULL) {
\t\t((void (*)(id, SEL, id, id))fix364_delegate_input)(self, selector, controller, error);
\t}
}

static void *
fix364_delegate_buffer_fn(id self, SEL selector, id controller, id input, unsigned int type)
{
\tstatic unsigned said;
\tunsigned n = ++said;
\tvoid *buf = NULL;

\tif (fix364_delegate_buffer != NULL) {
\t\tbuf = ((void *(*)(id, SEL, id, id, unsigned int))fix364_delegate_buffer)(self, selector, controller, input, type);
\t}
\tif (n <= 16) {
\t\tsay("hakios: mediaserverd: fix_364: encoder delegate new-buffer #%u controller=%p input=%p type=%u -> %p\\n",
\t\t    n, controller, input, type, buf);
\t}
\treturn buf;
}

static void
fix364_ctrl_process_fn(id self, SEL selector)
{
\tstatic unsigned said;
\tunsigned n = ++said;
\tif (n <= 16) say("hakios: mediaserverd: fix_364: encoder controller process enter #%u self=%p\\n", n, self);
\tif (fix364_ctrl_process != NULL) ((void (*)(id, SEL))fix364_ctrl_process)(self, selector);
\tif (n <= 16) say("hakios: mediaserverd: fix_364: encoder controller process exit #%u self=%p\\n", n, self);
}

static void
fix364_ctrl_process_sbuf_fn(id self, SEL selector)
{
\tstatic unsigned said;
\tunsigned n = ++said;
\tif (n <= 16) say("hakios: mediaserverd: fix_364: encoder controller _processSbuf enter #%u self=%p\\n", n, self);
\tif (fix364_ctrl_process_sbuf != NULL) ((void (*)(id, SEL))fix364_ctrl_process_sbuf)(self, selector);
\tif (n <= 16) say("hakios: mediaserverd: fix_364: encoder controller _processSbuf exit #%u self=%p\\n", n, self);
}

static void
fix364_ctrl_new_input_fn(id self, SEL selector, id data)
{
\tstatic unsigned said;
\tunsigned n = ++said;
\tif (n <= 16) say("hakios: mediaserverd: fix_364: encoder controller new-input #%u self=%p data=%p (%s)\\n",
\t    n, self, data, data != nil ? object_getClassName(data) : "nil");
\tif (fix364_ctrl_new_input != NULL) ((void (*)(id, SEL, id))fix364_ctrl_new_input)(self, selector, data);
}

static void
fix364_ctrl_cancel_fn(id self, SEL selector)
{
\tstatic unsigned said;
\tunsigned n = ++said;
\tif (n <= 16) say("hakios: mediaserverd: fix_364: encoder controller cancel #%u self=%p\\n", n, self);
\tif (fix364_ctrl_cancel != NULL) ((void (*)(id, SEL))fix364_ctrl_cancel)(self, selector);
}

static void
fix364_ctrl_reset_fn(id self, SEL selector)
{
\tstatic unsigned said;
\tunsigned n = ++said;
\tif (n <= 16) say("hakios: mediaserverd: fix_364: encoder controller reset #%u self=%p\\n", n, self);
\tif (fix364_ctrl_reset != NULL) ((void (*)(id, SEL))fix364_ctrl_reset)(self, selector);
}

static void
fix364_hook_method(Class cls, const char *name, SEL sel, IMP *original, IMP replacement)
{
\tMethod m = class_getInstanceMethod(cls, sel);
\tif (m == NULL) {
\t\tsay("hakios: mediaserverd: fix_364: %s has no %s\\n", name, sel_getName(sel));
\t\treturn;
\t}
\t*original = method_getImplementation(m);
\tclass_replaceMethod(cls, sel, replacement, method_getTypeEncoding(m));
\tsay("hakios: mediaserverd: fix_364: %s %s replaced original=%p\\n", name, sel_getName(sel), *original);
}

static void
fix361_say_methods(const char *name, Class cls)
"""
    if anchor not in s:
        raise SystemExit('fix_364: say_methods anchor missing')
    s = s.replace(anchor, new, 1)

    old = """\t\t\tif (em != NULL) {
\t\t\t\tfix363_encoder_error_original = method_getImplementation(em);
\t\t\t\tclass_replaceMethod(enc, esel, (IMP)fix363_encoder_error, method_getTypeEncoding(em));
\t\t\t\tsay("hakios: mediaserverd: fix_363: BWPhotoEncoderNode handleNodeError replaced original=%p\\n",
\t\t\t\t    fix363_encoder_error_original);
\t\t\t}
\t\t}
\t}
"""
    new = """\t\t\tif (em != NULL) {
\t\t\t\tfix363_encoder_error_original = method_getImplementation(em);
\t\t\t\tclass_replaceMethod(enc, esel, (IMP)fix363_encoder_error, method_getTypeEncoding(em));
\t\t\t\tsay("hakios: mediaserverd: fix_363: BWPhotoEncoderNode handleNodeError replaced original=%p\\n",
\t\t\t\t    fix363_encoder_error_original);
\t\t\t}
\t\t}
\t\tfix364_hook_method(enc, "BWPhotoEncoderNode", sel_registerName("processorController:didFinishProcessingSampleBuffer:type:processorInput:err:"),
\t\t    &fix364_delegate_sbuf, (IMP)fix364_delegate_sbuf_fn);
\t\tfix364_hook_method(enc, "BWPhotoEncoderNode", sel_registerName("processorController:didFinishProcessingInput:err:"),
\t\t    &fix364_delegate_input, (IMP)fix364_delegate_input_fn);
\t\tfix364_hook_method(enc, "BWPhotoEncoderNode", sel_registerName("processorController:newOutputPixelBufferForProcessorInput:type:"),
\t\t    &fix364_delegate_buffer, (IMP)fix364_delegate_buffer_fn);
\t}
"""
    if old not in s:
        raise SystemExit('fix_364: encoder error hook anchor missing')
    s = s.replace(old, new, 1)

    old = """\t{
\t\tClass ctrl = objc_getClass("BWPhotoEncoderController");
\t\tif (ctrl != Nil) {
\t\t\tfix361_say_methods("BWPhotoEncoderController", ctrl);
\t\t}
\t}
"""
    new = """\t{
\t\tClass ctrl = objc_getClass("BWPhotoEncoderController");
\t\tif (ctrl != Nil) {
\t\t\tfix361_say_methods("BWPhotoEncoderController", ctrl);
\t\t\tfix364_hook_method(ctrl, "BWPhotoEncoderController", sel_registerName("process"),
\t\t\t    &fix364_ctrl_process, (IMP)fix364_ctrl_process_fn);
\t\t\tfix364_hook_method(ctrl, "BWPhotoEncoderController", sel_registerName("_processSbuf"),
\t\t\t    &fix364_ctrl_process_sbuf, (IMP)fix364_ctrl_process_sbuf_fn);
\t\t\tfix364_hook_method(ctrl, "BWPhotoEncoderController", sel_registerName("inputReceivedNewInputData:"),
\t\t\t    &fix364_ctrl_new_input, (IMP)fix364_ctrl_new_input_fn);
\t\t\tfix364_hook_method(ctrl, "BWPhotoEncoderController", sel_registerName("cancelProcessing"),
\t\t\t    &fix364_ctrl_cancel, (IMP)fix364_ctrl_cancel_fn);
\t\t\tfix364_hook_method(ctrl, "BWPhotoEncoderController", sel_registerName("reset"),
\t\t\t    &fix364_ctrl_reset, (IMP)fix364_ctrl_reset_fn);
\t\t}
\t}
"""
    if old not in s:
        raise SystemExit('fix_364: controller hook anchor missing')
    s = s.replace(old, new, 1)
    open(p, 'w', newline='\n').write(s)
    print('fix_364: inject_media applied')
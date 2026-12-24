#!/usr/bin/env python3
# fix_361: the sensor's ID in the StillImage metadata (UBProcessorV3 looks its tuning up by it;
# D421's CameraSetup.plist: back 0x0503, front 0x0514), and probes around BWUBNode: its method
# list, renderSampleBuffer:forInput: entry/exit, and where a big picture's output really goes.
p = 'src/camera_device.c'
s = open(p).read()
if 'fix_361: SensorID' not in s:
    old = """\tif (kcrop == NULL) {
\t\tsay("StillImage: fix_360: no TotalSensorCropRect key");
\t}
}
"""
    new = """\tif (kcrop == NULL) {
\t\tsay("StillImage: fix_360: no TotalSensorCropRect key");
\t}
\t{
\t\t/* fix_361: the sensor's ID: UBProcessorV3 picks its tuning by it (D421: back 0x0503, front 0x0514) */
\t\tCFStringRef ksid = still_key("kFigCaptureStreamMetadata_SensorID", CFSTR("SensorID"));
\t\tint64_t sid = s->camera->sensor == 2 ? 0x0514 : 0x0503;
\t\tstatic unsigned said_sid;

\t\tn = number_i(sid);
\t\tCFDictionarySetValue(m, ksid, n);
\t\tCFRelease(n);
\t\tif (said_sid < 4) {
\t\t\tsaid_sid++;
\t\t\tsay("StillImage: fix_361: SensorID=%lld (%#llx) in the frame's metadata", (long long)sid, (long long)sid);
\t\t}
\t}
}
"""
    if old not in s:
        raise SystemExit('fix_361: still metadata end anchor missing')
    s = s.replace(old, new, 1)
    open(p, 'w', newline='\n').write(s)
    print('fix_361: camera_device applied')

p = 'src/inject_media.c'
s = open(p).read()
if 'fix361_say_render' not in s:
    old = """\t\tif (image != NULL && CVPixelBufferGetWidth(image) >= 2000 && big_said < 80) {
\t\t\tid node = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("node"));
\t\t\tbig_said++;
\t\t\tsay("hakios: mediaserverd: fix_359: big picture out of %s (%zux%zu) out=%p #%u\\n",
\t\t\t    node != NULL ? object_getClassName(node) : "(nil)", CVPixelBufferGetWidth(image),
\t\t\t    CVPixelBufferGetHeight(image), self, big_said);
\t\t}
"""
    new = """\t\tif (image != NULL && CVPixelBufferGetWidth(image) >= 2000 && big_said < 80) {
\t\t\tid node = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("node"));
\t\t\tid conn = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("connection"));
\t\t\tid inp = conn != NULL ? ((id (*)(id, SEL))objc_msgSend)(conn, sel_registerName("input")) : nil;
\t\t\tid dst = inp != NULL ? ((id (*)(id, SEL))objc_msgSend)(inp, sel_registerName("node")) : nil;
\t\t\tbig_said++;
\t\t\tsay("hakios: mediaserverd: fix_359: big picture out of %s (%zux%zu) out=%p dst=%s #%u\\n",
\t\t\t    node != NULL ? object_getClassName(node) : "(nil)", CVPixelBufferGetWidth(image),
\t\t\t    CVPixelBufferGetHeight(image), self, dst != NULL ? object_getClassName(dst) : "(none)", big_said);
\t\t}
"""
    if old not in s:
        raise SystemExit('fix_361: emit big picture anchor missing')
    s = s.replace(old, new, 1)

    old = """\tif (output != nil) {
\t\t((void (*)(id, SEL, void *))objc_msgSend)(output, sel_registerName("emitSampleBuffer:"), sample_buffer);
\t}
}

static bool
is_node(id node, const char *name)
"""
    new = """\tif (output != nil) {
\t\t((void (*)(id, SEL, void *))objc_msgSend)(output, sel_registerName("emitSampleBuffer:"), sample_buffer);
\t}
}

/* fix_361: look inside BWUBNode: list its methods and log its render call; same for filter/encoder */
static IMP fix361_bwub_original, fix361_filter_original, fix361_encoder_original;

static void
fix361_say_render(const char *who, const char *phase, id self, unsigned n, void *sample_buffer)
{
\tCVImageBufferRef image = sample_buffer != NULL ? CMSampleBufferGetImageBuffer((CMSampleBufferRef)sample_buffer) : NULL;

\tsay("hakios: mediaserverd: fix_361: %s render %s #%u self=%p sb=%p %zux%zu\\n", who, phase, n, self,
\t    sample_buffer, image != NULL ? CVPixelBufferGetWidth(image) : 0,
\t    image != NULL ? CVPixelBufferGetHeight(image) : 0);
}

static void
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

static void
fix361_filter_render(id self, SEL selector, void *sample_buffer, id input)
{
\tstatic unsigned count;
\tunsigned n = ++count;

\tif (n <= 40) fix361_say_render("BWStillImageFilterNode", "enter", self, n, sample_buffer);
\tif (fix361_filter_original != NULL) {
\t\t((void (*)(id, SEL, void *, id))fix361_filter_original)(self, selector, sample_buffer, input);
\t}
\tif (n <= 40) fix361_say_render("BWStillImageFilterNode", "exit", self, n, sample_buffer);
}

static void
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

static void
fix361_say_methods(const char *name, Class cls)
{
\tunsigned count = 0, i;
\tMethod *methods = class_copyMethodList(cls, &count);

\tsay("hakios: mediaserverd: fix_361: %s own methods=%u\\n", name, count);
\tfor (i = 0; methods != NULL && i < count && i < 80; i++) {
\t\tsay("hakios: mediaserverd: fix_361:   %s %s\\n", name, sel_getName(method_getName(methods[i])));
\t}
\tif (methods != NULL) {
\t\tfree(methods);
\t}
}

static void
fix361_hook_render(Class cls, const char *name, IMP *original, IMP replacement)
{
\tSEL sel = sel_registerName("renderSampleBuffer:forInput:");
\tMethod method = class_getInstanceMethod(cls, sel);

\tif (method == NULL) {
\t\tsay("hakios: mediaserverd: fix_361: %s has no renderSampleBuffer:forInput:\\n", name);
\t\treturn;
\t}
\t*original = method_getImplementation(method);
\tclass_replaceMethod(cls, sel, replacement, method_getTypeEncoding(method));
\tsay("hakios: mediaserverd: fix_361: %s renderSampleBuffer:forInput: replaced original=%p\\n", name, *original);
}

static void
install_bw_diag(void)
{
\tstatic bool done;
\tClass ub, flt, enc;

\tif (done) {
\t\treturn;
\t}
\tub = objc_getClass("BWUBNode");
\tif (ub == Nil) {
\t\treturn;
\t}
\tdone = true;
\tfix361_say_methods("BWUBNode", ub);
\tfix361_hook_render(ub, "BWUBNode", &fix361_bwub_original, (IMP)fix361_bwub_render);
\tflt = objc_getClass("BWStillImageFilterNode");
\tif (flt != Nil) {
\t\tfix361_hook_render(flt, "BWStillImageFilterNode", &fix361_filter_original, (IMP)fix361_filter_render);
\t}
\tenc = objc_getClass("BWPhotoEncoderNode");
\tif (enc != Nil) {
\t\tfix361_hook_render(enc, "BWPhotoEncoderNode", &fix361_encoder_original, (IMP)fix361_encoder_render);
\t}
}

static bool
is_node(id node, const char *name)
"""
    if old not in s:
        raise SystemExit('fix_361: gnr_render anchor missing')
    s = s.replace(old, new, 1)

    old = """probe_graph_add_node(id self, SEL selector, id node, id *error)
{
    BOOL ok = ((BOOL (*)(id, SEL, id, id *))original_graph_add_node)(self, selector, node, error);
"""
    new = """probe_graph_add_node(id self, SEL selector, id node, id *error)
{
    install_bw_diag();
    BOOL ok = ((BOOL (*)(id, SEL, id, id *))original_graph_add_node)(self, selector, node, error);
"""
    if old not in s:
        raise SystemExit('fix_361: add_node anchor missing')
    s = s.replace(old, new, 1)

    old = """\t\tmethod_setImplementation(method, r->replacement);
\t\tr->done = true;
\t\tsay("hakios: mediaserverd: %c[%s %s] replaced\\n", r->instance ? '-' : '+', r->class_name, r->selector);
\t}
}
"""
    new = """\t\tmethod_setImplementation(method, r->replacement);
\t\tr->done = true;
\t\tsay("hakios: mediaserverd: %c[%s %s] replaced\\n", r->instance ? '-' : '+', r->class_name, r->selector);
\t}
\tinstall_bw_diag();
}
"""
    if old not in s:
        raise SystemExit('fix_361: image_added end anchor missing')
    s = s.replace(old, new, 1)

    open(p, 'w', newline='\n').write(s)
    print('fix_361: inject_media applied')
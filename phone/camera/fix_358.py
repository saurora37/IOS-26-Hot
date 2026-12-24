#!/usr/bin/env python3
# fix_358: make the StillImage output usable for a photograph.
#
# 1) The graph rewrites VideoOutputConfigurations at shutter time with a
#    one-field StillImage config that has no BufferPool.  Keep the last valid
#    graph pool for each output and fall back to it when a config update omits
#    BufferPool (the pool is created by the graph for the still output).
# 2) Render packed 10-bit still formats (pf20 / xf20 / x420) as well as 420f,
#    using the existing software ISP still renderer followed by packing.
# 3) deliver() reports whether a buffer was really handed to the graph; only
#    then consume stills_wanted and log "the photograph is given".  A missing
#    pool or unsupported buffer no longer loses the shutter request.
p = 'src/camera_device.c'
s = open(p).read()
if 'fix_358: saved still pool' in s:
    raise SystemExit(0)

# --- packed 10-bit formats -------------------------------------------------
old = """#define PF_BGRA         0x42475241      /* 'BGRA' */
"""
new = """#define PF_BGRA         0x42475241      /* 'BGRA' */
#define PF_X420         0x78343230      /* 'x420' */
#define PF_XF20         0x78663230      /* 'xf20' */
#define PF_PF20         0x70663230      /* 'pf20' */
"""
if old not in s:
    raise SystemExit('fix_358: pixel format defines missing')
s = s.replace(old, new, 1)

# --- output: remember the last graph pool and whether no-pool was logged ---
old = """struct output {
\tconst char *    name;
\tCFDictionaryRef config;                 /* from VideoOutputConfigurations */
\tbool            enabled;
\tvoid *          handler;                /* a block: ^(CVPixelBufferRef, CMTime) */
\tbool            said_shape;
\tuint64_t        delivered, refused;
\tuint64_t        rate_frames, rate_first, rate_last; /* actual successful output callbacks */
\tCVPixelBufferRef held[HELD];            /* the pictures given last, kept from the pool (see deliver) */
\tunsigned        held_next;
\tbool            said_pool;
};
"""
new = """struct output {
\tconst char *    name;
\tCFDictionaryRef config;                 /* from VideoOutputConfigurations */
\tCVPixelBufferPoolRef saved_pool;        /* fix_358: saved still pool = last graph pool seen in config */
\tbool            enabled;
\tvoid *          handler;                /* a block: ^(CVPixelBufferRef, CMTime) */
\tbool            said_shape;
\tuint64_t        delivered, refused;
\tuint64_t        rate_frames, rate_first, rate_last; /* actual successful output callbacks */
\tCVPixelBufferRef held[HELD];            /* the pictures given last, kept from the pool (see deliver) */
\tunsigned        held_next;
\tbool            said_pool;
\tbool            said_no_pool;
};
"""
if old not in s:
    raise SystemExit('fix_358: struct output anchor missing')
s = s.replace(old, new, 1)

# --- output_state: log the pool-less StillImage config once -----------------
old = """\tsay("%s %s: handler=%u config=%u fields=%ld pool=%s enabled=%u", when, out->name, out->handler != NULL,
\t    out->config != NULL, (long)fields, valid_pool ? "CVPixelBufferPool" : pool != NULL ? "wrong-type" : "none",
\t    out->enabled);
}
"""
new = """\tsay("%s %s: handler=%u config=%u fields=%ld pool=%s enabled=%u", when, out->name, out->handler != NULL,
\t    out->config != NULL, (long)fields, valid_pool ? "CVPixelBufferPool" : pool != NULL ? "wrong-type" : "none",
\t    out->enabled);
\tif (strcmp(out->name, "StillImage") == 0 && out->config != NULL && fields == 1 && !valid_pool) {
\t\tstatic unsigned said_pool_less;
\t\tif (said_pool_less < 3) {
\t\t\tconst void *k = NULL, *v = NULL;
\t\t\tchar name[80] = "?";

\t\t\tsaid_pool_less++;
\t\t\tCFDictionaryGetKeysAndValues(out->config, &k, &v);
\t\t\tif (k != NULL && CFGetTypeID(k) == CFStringGetTypeID()) {
\t\t\t\tCFStringGetCString((CFStringRef)k, name, sizeof(name), kCFStringEncodingUTF8);
\t\t\t}
\t\t\tsay("StillImage: pool-less config key=%s value=%s", name, v != NULL ? "set" : "null");
\t\t}
\t}
}
"""
if old not in s:
    raise SystemExit('fix_358: output_state anchor missing')
s = s.replace(old, new, 1)

# --- remember pool when VideoOutputConfigurations is assigned --------------
old = """\t\t\tif (configs) {
\t\t\t\tif (out->config != NULL) {
\t\t\t\t\tCFRelease(out->config);
\t\t\t\t}
\t\t\t\tlet_go(out);
\t\t\t\tout->config = CFGetTypeID(values[i]) == CFDictionaryGetTypeID() ? CFRetain(values[i]) : NULL;
\t\t\t} else if (enabled) {
"""
new = """\t\t\tif (configs) {
\t\t\t\tif (out->config != NULL) {
\t\t\t\t\tCFRelease(out->config);
\t\t\t\t}
\t\t\t\tlet_go(out);
\t\t\t\tout->config = CFGetTypeID(values[i]) == CFDictionaryGetTypeID() ? CFRetain(values[i]) : NULL;
\t\t\t\tif (out->config != NULL) {
\t\t\t\t\tCFTypeRef p = CFDictionaryGetValue(out->config, CFSTR("BufferPool"));

\t\t\t\t\tif (p != NULL && CFGetTypeID(p) == CVPixelBufferPoolGetTypeID() && out->saved_pool != (CVPixelBufferPoolRef)p) {
\t\t\t\t\t\tif (out->saved_pool != NULL) {
\t\t\t\t\t\t\tCFRelease(out->saved_pool);
\t\t\t\t\t\t}
\t\t\t\t\t\tout->saved_pool = (CVPixelBufferPoolRef)CFRetain(p);
\t\t\t\t\t}
\t\t\t\t}
\t\t\t} else if (enabled) {
"""
if old not in s:
    raise SystemExit('fix_358: config assignment anchor missing')
s = s.replace(old, new, 1)

# --- render job + pack helpers ---------------------------------------------
old = """struct render_job {
\tconst struct isp *isp;
\tconst struct hakios_camera_frame *f;
\tconst uint8_t *raw;
\tCVPixelBufferRef pb;
\tuint32_t format, width, height, pieces;
\tbool still;                     /* the photograph: every pixel of the sensor (isp_render_still_nv12) */
};

static void
render_piece(void *context, size_t i)
{
\tstruct render_job *j = context;
\tuint32_t rows = (j->height + j->pieces - 1) / j->pieces, first = (uint32_t)i * rows, end = first + rows;

\tfirst &= ~1u;
\tend = i + 1 == j->pieces ? j->height : end & ~1u;
\tif (j->format == PF_BGRA) {
\t\tisp_render_bgra(j->isp, j->f, j->raw, CVPixelBufferGetBaseAddress(j->pb), CVPixelBufferGetBytesPerRow(j->pb), j->width,
\t\t    j->height, first, end);
\t} else if (j->still) {
\t\tisp_render_still_nv12(j->isp, j->f, j->raw, CVPixelBufferGetBaseAddressOfPlane(j->pb, 0),
\t\t    CVPixelBufferGetBytesPerRowOfPlane(j->pb, 0), CVPixelBufferGetBaseAddressOfPlane(j->pb, 1),
\t\t    CVPixelBufferGetBytesPerRowOfPlane(j->pb, 1), j->width, j->height, first, end, j->format == PF_420V);
\t} else {
\t\tisp_render_nv12(j->isp, j->f, j->raw, CVPixelBufferGetBaseAddressOfPlane(j->pb, 0), CVPixelBufferGetBytesPerRowOfPlane(j->pb, 0),
\t\t    CVPixelBufferGetBaseAddressOfPlane(j->pb, 1), CVPixelBufferGetBytesPerRowOfPlane(j->pb, 1), j->width, j->height, first, end,
\t\t    j->format == PF_420V);
\t}
}
"""
new = """struct render_job {
\tconst struct isp *isp;
\tconst struct hakios_camera_frame *f;
\tconst uint8_t *raw;
\tCVPixelBufferRef pb;
\tuint32_t format, width, height, pieces;
\tbool still;                     /* the photograph: every pixel of the sensor (isp_render_still_nv12) */
\tuint8_t *y8, *uv8;              /* packed 10-bit still: 8-bit picture first (pack_pf20/pack_x420) */
\tsize_t row8;
};

static void
pack_x420_row(const uint8_t *in, uint8_t *out, size_t samples)
{
\tuint16_t *w = (uint16_t *)out;

\tfor (size_t i = 0; i < samples; i++) {
\t\tw[i] = (uint16_t)(((uint32_t)in[i] << 2 | in[i] >> 6) << 6);
\t}
}

static void
pack_pf20_row(const uint8_t *in, uint8_t *out, size_t samples)
{
\tuint32_t *w = (uint32_t *)out;
\tsize_t i = 0;

\tfor (; i + 3 <= samples; i += 3) {
\t\tuint32_t a = (uint32_t)in[i] << 2 | in[i] >> 6, b = (uint32_t)in[i + 1] << 2 | in[i + 1] >> 6,
\t\t    c = (uint32_t)in[i + 2] << 2 | in[i + 2] >> 6;
\t\t*w++ = a | b << 10 | c << 20;
\t}
\tif (i < samples) {
\t\tuint32_t word = 0;
\t\tfor (int k = 0; i < samples; i++, k++) {
\t\t\tword |= ((uint32_t)in[i] << 2 | in[i] >> 6) << (10 * k);
\t\t}
\t\t*w = word;
\t}
}

static void
render_piece(void *context, size_t i)
{
\tstruct render_job *j = context;
\tuint32_t rows = (j->height + j->pieces - 1) / j->pieces, first = (uint32_t)i * rows, end = first + rows;

\tfirst &= ~1u;
\tend = i + 1 == j->pieces ? j->height : end & ~1u;
\tif (j->format == PF_BGRA) {
\t\tisp_render_bgra(j->isp, j->f, j->raw, CVPixelBufferGetBaseAddress(j->pb), CVPixelBufferGetBytesPerRow(j->pb), j->width,
\t\t    j->height, first, end);
\t} else if (j->format == PF_PF20 || j->format == PF_XF20 || j->format == PF_X420) {
\t\tvoid (*pack)(const uint8_t *, uint8_t *, size_t) = j->format == PF_PF20 ? pack_pf20_row : pack_x420_row;
\t\tuint8_t *y = CVPixelBufferGetBaseAddressOfPlane(j->pb, 0), *uv = CVPixelBufferGetBaseAddressOfPlane(j->pb, 1);
\t\tsize_t yr = CVPixelBufferGetBytesPerRowOfPlane(j->pb, 0), uvr = CVPixelBufferGetBytesPerRowOfPlane(j->pb, 1);

\t\tisp_render_still_nv12(j->isp, j->f, j->raw, j->y8, j->row8, j->uv8, j->row8, j->width, j->height, first, end,
\t\t    j->format == PF_X420);
\t\tfor (uint32_t r = first; r < end; r++) {
\t\t\tpack(j->y8 + (size_t)r * j->row8, y + (size_t)r * yr, j->width);
\t\t}
\t\tfor (uint32_t r = first / 2; r < (end + 1) / 2; r++) {
\t\t\tpack(j->uv8 + (size_t)r * j->row8, uv + (size_t)r * uvr, j->width & ~1u);
\t\t}
\t} else if (j->still) {
\t\tisp_render_still_nv12(j->isp, j->f, j->raw, CVPixelBufferGetBaseAddressOfPlane(j->pb, 0),
\t\t    CVPixelBufferGetBytesPerRowOfPlane(j->pb, 0), CVPixelBufferGetBaseAddressOfPlane(j->pb, 1),
\t\t    CVPixelBufferGetBytesPerRowOfPlane(j->pb, 1), j->width, j->height, first, end, j->format == PF_420V);
\t} else {
\t\tisp_render_nv12(j->isp, j->f, j->raw, CVPixelBufferGetBaseAddressOfPlane(j->pb, 0), CVPixelBufferGetBytesPerRowOfPlane(j->pb, 0),
\t\t    CVPixelBufferGetBaseAddressOfPlane(j->pb, 1), CVPixelBufferGetBytesPerRowOfPlane(j->pb, 1), j->width, j->height, first, end,
\t\t    j->format == PF_420V);
\t}
}
"""
if old not in s:
    raise SystemExit('fix_358: render_job/render_piece anchor missing')
s = s.replace(old, new, 1)

# --- output_buffer: fall back to the saved graph pool ----------------------
old = """static CVPixelBufferRef
output_buffer(struct output *out)
{
\tCVPixelBufferPoolRef pool = NULL;
\tCVPixelBufferRef pb = NULL;
\tCFTypeRef value = out->config != NULL ? CFDictionaryGetValue(out->config, CFSTR("BufferPool")) : NULL;

\t/*
\t * The graph makes the pool itself and hands it over in the output's configuration
\t * (kFigCaptureStreamVideoOutputConfigurationKey_BufferPool), sized and laid out as the node
\t * behind the output wants it (an IOSurface each, extra rows at the bottom where a scaler wants
\t * them, as few buffers as the node holds at once) -- there is nothing for this side to choose,
\t * and a buffer of our own making is not one the graph would take. The configuration carries no
\t * width or height: the pool's buffers have them.
\t */
\tif (value != NULL && CFGetTypeID(value) == CVPixelBufferPoolGetTypeID()) {
\t\tpool = (CVPixelBufferPoolRef)value;
\t}
\tif (pool == NULL) {
\t\tif (!out->said_shape) {
\t\t\tout->said_shape = true;
\t\t\tsay("%s: no pool of the graph's in the configuration: fields=%ld pool-type=%lu; no pictures", out->name,
\t\t\t    (long)(out->config != NULL ? CFDictionaryGetCount(out->config) : 0),
\t\t\t    value != NULL ? (unsigned long)CFGetTypeID(value) : 0ul);
\t\t}
\t\treturn NULL;
\t}
"""
new = """static CVPixelBufferRef
output_buffer(struct output *out)
{
\tCVPixelBufferPoolRef pool = NULL;
\tCVPixelBufferRef pb = NULL;
\tCFTypeRef value = out->config != NULL ? CFDictionaryGetValue(out->config, CFSTR("BufferPool")) : NULL;
\tbool from_saved = false;

\t/*
\t * The graph makes the pool itself and hands it over in the output's configuration
\t * (kFigCaptureStreamVideoOutputConfigurationKey_BufferPool), sized and laid out as the node
\t * behind the output wants it (an IOSurface each, extra rows at the bottom where a scaler wants
\t * them, as few buffers as the node holds at once) -- there is nothing for this side to choose,
\t * and a buffer of our own making is not one the graph would take. The configuration carries no
\t * width or height: the pool's buffers have them.
\t */
\tif (value != NULL && CFGetTypeID(value) == CVPixelBufferPoolGetTypeID()) {
\t\tpool = (CVPixelBufferPoolRef)value;
\t} else if (out->saved_pool != NULL) {
\t\t/* fix_358: the still capture config rewrite drops BufferPool; keep using the graph's last pool */
\t\tpool = out->saved_pool;
\t\tfrom_saved = true;
\t}
\tif (pool == NULL) {
\t\tif (!out->said_no_pool) {
\t\t\tout->said_no_pool = true;
\t\t\tsay("%s: no pool of the graph's in the configuration: fields=%ld pool-type=%lu; no pictures", out->name,
\t\t\t    (long)(out->config != NULL ? CFDictionaryGetCount(out->config) : 0),
\t\t\t    value != NULL ? (unsigned long)CFGetTypeID(value) : 0ul);
\t\t}
\t\treturn NULL;
\t}
"""
if old not in s:
    raise SystemExit('fix_358: output_buffer anchor missing')
s = s.replace(old, new, 1)

old = """\tif (!out->said_shape) {
\t\tuint32_t pf = CVPixelBufferGetPixelFormatType(pb);
\t\tout->said_shape = true;
\t\tsay("%s: graph pool buffer %ux%u %c%c%c%c planes=%zu row-bytes=%zu", out->name,
\t\t    (uint32_t)CVPixelBufferGetWidth(pb), (uint32_t)CVPixelBufferGetHeight(pb), pf >> 24, pf >> 16 & 255,
\t\t    pf >> 8 & 255, pf & 255, (size_t)CVPixelBufferGetPlaneCount(pb),
\t\t    (size_t)CVPixelBufferGetBytesPerRow(pb));
\t}
"""
new = """\tif (!out->said_shape) {
\t\tuint32_t pf = CVPixelBufferGetPixelFormatType(pb);
\t\tout->said_shape = true;
\t\tsay("%s: graph pool buffer %ux%u %c%c%c%c planes=%zu row-bytes=%zu%s", out->name,
\t\t    (uint32_t)CVPixelBufferGetWidth(pb), (uint32_t)CVPixelBufferGetHeight(pb), pf >> 24, pf >> 16 & 255,
\t\t    pf >> 8 & 255, pf & 255, (size_t)CVPixelBufferGetPlaneCount(pb),
\t\t    (size_t)CVPixelBufferGetBytesPerRow(pb), from_saved ? " (from saved graph pool)" : "");
\t}
"""
if old not in s:
    raise SystemExit('fix_358: shape log anchor missing')
s = s.replace(old, new, 1)

# --- deliver: bool result, packed 10-bit still support ---------------------
old = """static void
deliver(struct stream *s, struct output *out, const struct isp *isp, const struct hakios_camera_frame *f, const uint8_t *raw,
    CFDictionaryRef metadata)
{
\tbool trace = raphael_rear_only() && (out->delivered < 8 || out->delivered % 30 == 0);
\tuint64_t pool_begin = mach_absolute_time();
\tCVPixelBufferRef pb = output_buffer(out);
\tuint64_t pool_end = mach_absolute_time();
\tuint32_t pf, width, height;

\t(void)s;
\tif (pb == NULL) {
\t\treturn;
\t}
\tpf = CVPixelBufferGetPixelFormatType(pb);
\twidth = (uint32_t)CVPixelBufferGetWidth(pb);
\theight = (uint32_t)CVPixelBufferGetHeight(pb);
\tif (width == 0 || height == 0 || (pf != PF_420F && pf != PF_420V && pf != PF_BGRA)) {
\t\tif (out->delivered == 0 && out->said_shape == false) {
\t\t\tout->said_shape = true;
\t\t\tsay("%s: %ux%u %c%c%c%c buffers are not for this ISP", out->name, width, height, pf >> 24, pf >> 16 & 255,
\t\t\t    pf >> 8 & 255, pf & 255);
\t\t}
\t\tCVPixelBufferRelease(pb);
\t\treturn;
\t}
\tCVPixelBufferLockBaseAddress(pb, 0);

\t/* Retain upstream's eight groups: the 32-group experiment did not show
\t * a repeatable device gain. */
\tuint32_t pieces = 8;
\t/* AE/AWB updates the live ISP state while the camera worker is acquiring
\t * the next frame.  Rendering pieces directly from that state lets
\t * different horizontal bands of one output use different gains, CCM or
\t * lens-shading values.  Take one frame-local snapshot so every piece is
\t * rendered with exactly the same colour and exposure state. */
\tstruct isp frame_isp = *isp;
\tframe_isp.preview = strcmp(out->name, "StillImage") != 0;
\tstruct render_job job = { &frame_isp, f, raw, pb, pf, width, height, pieces, strcmp(out->name, "StillImage") == 0 && pf != PF_BGRA };
\tuint64_t began = mach_absolute_time();

\tbool lsc_cached = isp_preview_lsc_prepare(&frame_isp, f, width, height);
\tuint64_t prepared = mach_absolute_time();
\tdispatch_apply_f(job.pieces, dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), &job, render_piece);
\tuint64_t rendered = mach_absolute_time();
\tisp_preview_lsc_release(&frame_isp);
"""
new = """static bool
deliver(struct stream *s, struct output *out, const struct isp *isp, const struct hakios_camera_frame *f, const uint8_t *raw,
    CFDictionaryRef metadata)
{
\tbool trace = raphael_rear_only() && (out->delivered < 8 || out->delivered % 30 == 0);
\tuint64_t pool_begin = mach_absolute_time();
\tCVPixelBufferRef pb = output_buffer(out);
\tuint64_t pool_end = mach_absolute_time();
\tuint32_t pf, width, height;
\tbool still = strcmp(out->name, "StillImage") == 0;

\t(void)s;
\tif (pb == NULL) {
\t\treturn false;
\t}
\tpf = CVPixelBufferGetPixelFormatType(pb);
\twidth = (uint32_t)CVPixelBufferGetWidth(pb);
\theight = (uint32_t)CVPixelBufferGetHeight(pb);
\tif (width == 0 || height == 0 || (pf != PF_420F && pf != PF_420V && pf != PF_BGRA &&
\t    !((pf == PF_PF20 || pf == PF_XF20 || pf == PF_X420) && still))) {
\t\tif (out->delivered == 0 && out->said_shape == false) {
\t\t\tout->said_shape = true;
\t\t\tsay("%s: %ux%u %c%c%c%c buffers are not for this ISP", out->name, width, height, pf >> 24, pf >> 16 & 255,
\t\t\t    pf >> 8 & 255, pf & 255);
\t\t}
\t\tCVPixelBufferRelease(pb);
\t\treturn false;
\t}
\tCVPixelBufferLockBaseAddress(pb, 0);

\t/* Retain upstream's eight groups: the 32-group experiment did not show
\t * a repeatable device gain. */
\tuint32_t pieces = 8;
\t/* AE/AWB updates the live ISP state while the camera worker is acquiring
\t * the next frame.  Rendering pieces directly from that state lets
\t * different horizontal bands of one output use different gains, CCM or
\t * lens-shading values.  Take one frame-local snapshot so every piece is
\t * rendered with exactly the same colour and exposure state. */
\tstruct isp frame_isp = *isp;
\tframe_isp.preview = !still;
\tstruct render_job job = { &frame_isp, f, raw, pb, pf, width, height, pieces, still && pf != PF_BGRA, NULL, NULL, 0 };
\tuint8_t *picture8 = NULL;

\tif (pf == PF_PF20 || pf == PF_XF20 || pf == PF_X420) {
\t\tjob.row8 = ((size_t)width + 63) & ~(size_t)63;
\t\tpicture8 = malloc(job.row8 * (height + (height + 1) / 2));
\t\tif (picture8 == NULL) {
\t\t\tsay("%s: no memory for the 8-bit picture (%ux%u)", out->name, width, height);
\t\t\tCVPixelBufferUnlockBaseAddress(pb, 0);
\t\t\tCVPixelBufferRelease(pb);
\t\t\treturn false;
\t\t}
\t\tjob.y8 = picture8;
\t\tjob.uv8 = picture8 + job.row8 * height;
\t}
\tuint64_t began = mach_absolute_time();

\tbool lsc_cached = isp_preview_lsc_prepare(&frame_isp, f, width, height);
\tuint64_t prepared = mach_absolute_time();
\tdispatch_apply_f(job.pieces, dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), &job, render_piece);
\tuint64_t rendered = mach_absolute_time();
\tfree(picture8);
\tisp_preview_lsc_release(&frame_isp);
"""
if old not in s:
    raise SystemExit('fix_358: deliver head anchor missing')
s = s.replace(old, new, 1)

old = """\tif (out->delivered++ == 0) {
\t\tsay("%s: the first picture given (%ux%u %c%c%c%c)", out->name, width, height, pf >> 24, pf >> 16 & 255,
\t\t    pf >> 8 & 255, pf & 255);
\t}
}
"""
new = """\tif (out->delivered++ == 0) {
\t\tsay("%s: the first picture given (%ux%u %c%c%c%c)", out->name, width, height, pf >> 24, pf >> 16 & 255,
\t\t    pf >> 8 & 255, pf & 255);
\t}
\treturn true;
}
"""
if old not in s:
    raise SystemExit('fix_358: deliver exit anchor missing')
s = s.replace(old, new, 1)

# --- worker: consume a still request only when deliver succeeded -----------
old = """\t\t\tdeliver(s, out, &isp, f, raw, metadata);
\t\t\tif (still) {
\t\t\t\ts->stills_wanted--;
\t\t\t\tsay("the photograph is given (%llu so far)", (unsigned long long)++s->stills_given);
\t\t\t}
"""
new = """\t\t\tif (deliver(s, out, &isp, f, raw, metadata)) {
\t\t\t\tif (still) {
\t\t\t\t\ts->stills_wanted--;
\t\t\t\t\tsay("the photograph is given (%llu so far)", (unsigned long long)++s->stills_given);
\t\t\t\t}
\t\t\t} else if (still) {
\t\t\t\tstatic unsigned still_wait;
\t\t\t\tif (still_wait++ % 30 == 0) {
\t\t\t\t\tsay("StillImage: frame held back until the graph pool is usable (%u)", still_wait);
\t\t\t\t}
\t\t\t}
"""
if old not in s:
    raise SystemExit('fix_358: worker deliver anchor missing')
s = s.replace(old, new, 1)

# --- honest stream stop log ------------------------------------------------
old = """\tsay("stream: stop (%llu frames, %llu pictures given)", (unsigned long long)s->frames,
\t    (unsigned long long)s->out[0].delivered);
"""
new = """\tsay("stream: stop (%llu frames, %llu pictures given)", (unsigned long long)s->frames,
\t    (unsigned long long)s->stills_given);
"""
if old not in s:
    raise SystemExit('fix_358: stream_stop anchor missing')
s = s.replace(old, new, 1)

open(p, 'w', newline='\n').write(s)
print('fix_358 applied')
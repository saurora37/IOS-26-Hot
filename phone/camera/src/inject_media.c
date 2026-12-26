/*
 * libhakios.media.dylib: code of ours inside mediaserverd (see inject.c for how it gets there).
 *
 * mediaserverd is the audio server, and also the camera's: the capture stack of CMCapture lives
 * in the same process. Soon after it starts, that stack "prewarms" the Core Image filters of the
 * portrait mode, for which Core Image wants an OpenGL ES context; there is no GPU, the context
 * has no functions behind it, and the daemon jumps to address 0 -- every time launchd restarts
 * it. Nobody is going to take a portrait here: the prewarming is skipped.
 *
 * What the daemon is wanted for meanwhile is neither sound nor the camera: it is where
 * VideoToolbox decodes for everybody else (the service com.apple.coremedia.decompressionsession),
 * and a HEIC picture is HEVC inside. Without the daemon ImageIO has "no way to decode a HEIC",
 * and the stock wallpaper of iOS 16, whose layers are four such pictures, is its gradient alone.
 * There is no hardware decoder here; VideoToolbox takes its software one (VCPHEVC.videocodec).
 *
 * The flashlight (only where the kernel has one: torch=3, /dev/hakios-torch): Control Center's
 * button and AVFlashlight reach FigFlashlight in here, which asks the capture stack's device vendor
 * (+[BWFigCaptureDeviceVendor sharedCaptureDeviceVendor]) for the camera device and its back
 * camera's stream, and sets the stream's "TorchLevel" (0 to 1). Without a camera there is no
 * vendor (it is nil), every message to it does nothing, and FigFlashlight says it has set the level
 * when nothing has been. So where there is no vendor, FigFlashlight -- and only FigFlashlight,
 * by where it calls from -- is given one of ours, with a device and a stream whose torch level goes
 * to the kernel (see flashlight_*() below). Everybody else still gets none, as before.
 *
 * The camera (only where the kernel has one: cam=5, /dev/hakios-camera): the vendor is made for
 * everybody, with the create function of our capture device (camera_device.c) in place of the
 * one H10ISP.mediacapture would give for the iPhone's ISP; the capture graph is built around it and
 * its frames reach Camera.app's preview (see camera_device.c). Its stream takes the torch level too,
 * so FigFlashlight would need nothing of its own then (not tried yet).
 *
 * What the capture stack asks of hardware this phone has none of is refused here: there is no ISP
 * processing session, so there can be no video stabilization (see video_stabilization_method below).
 *
 * CMCapture is not loaded yet when this library is: the methods are replaced when its image
 * arrives.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <CoreMedia/CoreMedia.h>
#include <CoreVideo/CoreVideo.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Debug logs and frame dumps are opt-in only; the production overlay never creates this marker. */
static int
hakios_debug_enabled(void)
{
	static int cached = -1;

	if (cached < 0) {
		struct stat st;
		cached = stat("/private/var/local/hakios.debug", &st) == 0;
	}
	return cached;
}

static void
say(const char *format, ...)
{
	char line[256];
	va_list ap;
	int n;

	if (!hakios_debug_enabled())
		return;
	va_start(ap, format);
	n = vsnprintf(line, sizeof(line), format, ap);
	va_end(ap);
	if (n > (int)sizeof(line) - 1) {
		n = sizeof(line) - 1;
	}
	write(2, line, (size_t)n);
}

/* launchd gives mediaserverd /dev/null as its stderr; keep the library's log in a file instead. */
static void
redirect_stderr_to_log(void)
{
	static const char *const paths[] = {
		"/private/var/tmp/hakios_media.log",
		"/private/var/local/hakios_media.log",
		"/tmp/hakios_media.log",
	};
	if (!hakios_debug_enabled())
		return;
	for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
		int fd = open(paths[i], O_WRONLY | O_CREAT | O_APPEND, 0644);
		if (fd >= 0) {
			if (fd != STDERR_FILENO) {
				dup2(fd, STDERR_FILENO);
				close(fd);
			}
			return;
		}
	}
}

extern const void *_dyld_get_shared_cache_range(size_t *length);
extern void sys_icache_invalidate(void *start, size_t len);

#define CACHE_BASE 0x180000000UL                /* where the cache was built to be, before the slide */

static uintptr_t slide;

/* +[BWCoreImageFilterRenderer prewarmPortraitFilterVersion:semanticStyleFilters:] */
static void
prewarm_portrait_filter(__unused id self, __unused SEL selector, __unused int version, __unused BOOL styles)
{
}

/* ---- the flashlight ------------------------------------------------------------------------------- */

static int torch = -1;                  /* /dev/hakios-torch */
static bool camera;                     /* /dev/hakios-camera is there */
extern int hakios_camera_device_create(const void *allocator, const void *options, void **out);
static Class vendor_class, device_class, stream_class;
static IMP original_shared_vendor;
static unsigned torch_said;

/*
 * FigFlashlight's functions that ask for the vendor, unslid (20F66): flashlight_IsAvailable,
 * _NotifyForCurrentState and _setupDevice lie together, _teardownDevice apart.
 */
static const struct { uintptr_t from, to; } flashlight_code[] = {
	{ 0x1a1fb0830UL, 0x1a1fb0c5cUL }, { 0x1a1eee5c0UL, 0x1a1eee6e8UL },
};

/* +[BWFigCaptureDeviceVendor sharedCaptureDeviceVendor] */
static id
shared_vendor(id self, SEL selector)
{
	uintptr_t caller = (uintptr_t)__builtin_return_address(0) - slide;
	id vendor = ((id (*)(id, SEL))original_shared_vendor)(self, selector);
	static id ours, camera_vendor;
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

	if (vendor != NULL) {
		static bool said_existing;
		if (!said_existing) {
			said_existing = true;
			say("hakios: mediaserverd: the original sharedCaptureDeviceVendor returned %p (left as is)\n", vendor);
		}
		return vendor;
	}
	if (!camera && access("/dev/hakios-camera", F_OK) == 0) {
		camera = true;          /* (should the kernel have made it after mediaserverd started) */
		say("hakios: mediaserverd: the kernel has a camera (/dev/hakios-camera)\n");
	}
	if (camera) {
		pthread_mutex_lock(&lock);
		if (camera_vendor == NULL) {
			id made = ((id (*)(Class, SEL))objc_msgSend)(objc_getClass("BWFigCaptureDeviceVendor"), sel_registerName("alloc"));

			camera_vendor = ((id (*)(id, SEL, void *))objc_msgSend)(made, sel_registerName("initWithDefaultDeviceCreateFunction:"),
			    (void *)hakios_camera_device_create);
			say("hakios: mediaserverd: the camera's device vendor %s\n", camera_vendor ? "made (camera_device.c)" :
			    "CANNOT BE MADE");
		}
		pthread_mutex_unlock(&lock);
		return camera_vendor;
	}
	for (size_t i = 0; torch >= 0 && i < sizeof(flashlight_code) / sizeof(flashlight_code[0]); i++) {
		if (caller >= flashlight_code[i].from && caller < flashlight_code[i].to) {
			if (ours == NULL) {
				ours = class_createInstance(vendor_class, 0);
				say("hakios: mediaserverd: no camera, so no device vendor: FigFlashlight gets the flashlight's own\n");
			}
			return ours;
		}
	}
	return NULL;
}

static void
flashlight_set(uint32_t level)
{
	ssize_t written = write(torch, &level, sizeof(level));

	if (written != (ssize_t)sizeof(level) || torch_said < 40) {
		torch_said++;
		say("hakios: mediaserverd: the flashlight at %u of 1000%s\n", level, written == (ssize_t)sizeof(level) ? "" :
		    " (NOT TAKEN by /dev/hakios-torch)");
	}
}

/* the vendor's: one client, one device, always available to it */
static int
flashlight_register(__unused id self, __unused SEL selector, __unused int pid, __unused id description, __unused int priority,
    __unused BOOL steal, __unused BOOL share, __unused id handler)
{
	return 1;
}

static id
flashlight_copy_device(__unused id self, __unused SEL selector, __unused int client, __unused BOOL inform, int *error)
{
	if (error != NULL) {
		*error = 0;
	}
	return class_createInstance(device_class, 0);
}

static id
flashlight_copy_stream(__unused id self, __unused SEL selector, __unused int position, __unused int type, id device)
{
	return device != NULL && object_getClass(device) == device_class ? class_createInstance(stream_class, 0) : NULL;
}

static void
flashlight_take_back(__unused id self, __unused SEL selector, __unused id device, __unused int client, __unused BOOL inform)
{
	flashlight_set(0);
}

static BOOL
flashlight_active_equals(__unused id self, __unused SEL selector, id device)
{
	return device == NULL || object_getClass(device) == device_class;
}

/* the stream's -supportedProperties: none that FigFlashlight looks for ("HighCurrentTorchEnabled") */
static id
flashlight_stream_properties(__unused id self, __unused SEL selector)
{
	static CFDictionaryRef none;

	if (none == NULL) {
		none = CFDictionaryCreate(NULL, NULL, NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	}
	return (id)none;
}

/* the stream's -setProperty:value: -- "TorchLevel", 0 to 1, as thousandths to the kernel */
static int
flashlight_stream_set(__unused id self, __unused SEL selector, id key, id value)
{
	float level = 0;

	if (key != NULL && CFEqual((CFTypeRef)key, CFSTR("TorchLevel"))) {
		if (value != NULL && CFGetTypeID((CFTypeRef)value) == CFNumberGetTypeID()) {
			CFNumberGetValue((CFNumberRef)value, kCFNumberFloatType, &level);
		}
		level = level < 0 ? 0 : level > 1 ? 1 : level;
		flashlight_set((uint32_t)(level * 1000 + 0.5f));
	}
	return 0;
}

/*
 * Video stabilization, of which this hardware has none: the capture graph's VIS node
 * (-[FigCaptureVISPipeline _newVISNodeWithUpstreamOutput:...]) is made with the ISP's processing
 * session, and this device has no such session, so the node comes back nil, the VIS pipeline with
 * it, the movie file sink's tail pipeline with that, and captureSession_buildGraphWithConfiguration
 * tears the whole graph down -- the preview too, for all that the preview has nothing to do with
 * stabilizing a recording. The connection's stabilization method is where the whole stack reads the
 * wish from (+[FigVideoCaptureConnectionConfiguration videoStabilizationMethods:includeIris:] ->
 * cspc_getVideoStabilizationType -> the connections' FigCaptureVideoStabilizationType), and 0 there
 * means none: the graph is then built without a VIS pipeline anywhere
 * (+[FigCaptureVISPipeline visPipelineIsRequiredForFigCaptureVideoStabilizationType:] says no to
 * every type but 2 and 3), and recordings are as steady as the hand that holds the phone.
 */
static int
video_stabilization_method(id self, SEL selector)
{
	(void)self;
	(void)selector;
	return 0;
}

/*
 * The type the stack acts on. The connection configuration arrives from the application's
 * AVFoundation with the type in it, which is read straight out of the object and not computed from
 * the method above (-[FigCaptureSessionParsedConfiguration _computeVideoStabilizationTypes] only
 * fills in what the client left out), so the wish has to be refused here as well.
 */
static int
video_stabilization_type(id self, SEL selector)
{
	(void)self;
	(void)selector;
	return 0;                       /* kFigCaptureVideoStabilizationType_None */
}

/*
 * The microphone, which the capture stack has none of here. A capture session's sound comes through
 * CoreMedia's own capture audio session -- BWAudioSourceNode's start sets its properties and reads
 * its pull format, all of it through a brokered plug-in of the audio HAL -- and that plug-in is not
 * on this phone: the node's start comes back with 'nope', the HAL's word for "no such thing".
 *
 * Camera.app's session has an audio input in it, because it is a session for photographs and for
 * video both. The graph starts its source nodes late (startDeferredSourceNodesIfNeeded) and takes
 * the first error it gets for the whole graph's, so the session reported AVCaptureSessionRuntimeError
 * to the application, which took the session down and built it again, two seconds later, for ever:
 * the camera's preview came in bursts of five frames with the sensor powering down in between.
 *
 * The node is told that it started. It then produces no sound -- which is all a phone with no
 * capture audio has to offer -- and the rest of the graph, the preview and the photograph, runs.
 * Only that one error is swallowed: a microphone that is there and fails for another reason still
 * takes the session down, as it should. (The kernel's own microphone, adsp=1 mic=4, is a different
 * path: AVAudioRecorder and Voice Memos record through it, and nothing here touches it.)
 */
#define ERROR_NO_SUCH_THING     1852797029      /* 'nope' */

static IMP original_audio_source_start;

static BOOL
audio_source_start(id self, SEL selector, id *error)
{
	BOOL started = ((BOOL (*)(id, SEL, id *))original_audio_source_start)(self, selector, error);
	id made = error != NULL ? *error : NULL;
	static bool said;

	if (started) {
		return started;
	}
	if (made != NULL) {
		long code = ((long (*)(id, SEL))objc_msgSend)(made, sel_registerName("code"));
		if (!said) {
			said = true;
			say("hakios: mediaserverd: capture audio source start failed with 0x%lx (%ld): the camera runs without it\n",
			    (unsigned long)code, code);
		}
	}
	if (error != NULL) {
		*error = NULL;          /* (autoreleased by the capture stack: not ours to give back) */
	}
	return true;
}

/*
 * A photograph's quality prioritization, "speed" at the most. Asked for "balanced" (Camera.app's) or
 * "quality", the capture device takes a scene for a low-light one whenever a frame was exposed at
 * least as long as the sensor's still image stabilization threshold
 * (-[BWFigVideoCaptureDevice _isLowLightSceneUsingFrameStatisticsByPortType:]) -- a threshold from
 * the sensor's tuning in CameraSetup.plist, 0 for a sensor it has no tuning for, as ours -- and
 * then asks the stream for a bracket of four frames for SIS fusion (captureType 4, BWSISNode), which
 * this port has nothing to fuse with: the photograph never came. With "speed" it asks for one frame
 * (-_resolveStillImageCaptureTypeFromStatisticsByPortType:..., captureType 1), which the stream
 * gives (camera_device.c, StillImageCaptureNow).
 */
static IMP original_quality_prioritization;

static int
quality_prioritization(id self, SEL selector)
{
	int asked = ((int (*)(id, SEL))original_quality_prioritization)(self, selector);
	static bool said;

	if (asked > 1 && !said) {
		said = true;
		say("hakios: mediaserverd: a photograph's quality prioritization %d taken as 1 (speed): one frame, no SIS bracket\n",
		    asked);
	}
	return asked > 1 ? 1 : asked;
}

/*
 * A photograph's noise reduction (BWGNRNode, between the still image coordinator and the photo
 * encoder) is a FigSampleBufferProcessor of the iPhone's, which is handed the picture and never
 * hands one back here: the photograph stopped there, with no error, and the request with it (the
 * shutter's second press asked for nothing more). The picture goes past it to the node's output as
 * it came, as with no noise reduction to do.
 */
static void
gnr_render(id self, SEL selector, void *sample_buffer, id input)
{
	id output = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("output"));
	static bool said;

	(void)selector, (void)input;
	if (!said) {
		said = true;
		say("hakios: mediaserverd: a photograph goes past the noise reduction, which has nothing to do it with here\n");
	}
	if (output != nil) {
		((void (*)(id, SEL, void *))objc_msgSend)(output, sel_registerName("emitSampleBuffer:"), sample_buffer);
	}
}

/* fix_361: look inside BWUBNode: list its methods and log its render call; same for filter/encoder */
static IMP fix361_bwub_original, fix361_filter_original, fix361_encoder_original, fix361_meteor_original;
static IMP fix363_sink_original;

static void
fix361_say_render(const char *who, const char *phase, id self, unsigned n, void *sample_buffer)
{
	CVImageBufferRef image = sample_buffer != NULL ? CMSampleBufferGetImageBuffer((CMSampleBufferRef)sample_buffer) : NULL;

	say("hakios: mediaserverd: fix_361: %s render %s #%u self=%p sb=%p %zux%zu\n", who, phase, n, self,
	    sample_buffer, image != NULL ? CVPixelBufferGetWidth(image) : 0,
	    image != NULL ? CVPixelBufferGetHeight(image) : 0);
}

static void
fix361_bwub_render(id self, SEL selector, void *sample_buffer, id input)
{
	static unsigned count, sent;
	unsigned n = ++count;
	CFDictionaryRef metadata = NULL;
	CFStringRef *md_key = dlsym(RTLD_DEFAULT, "kFigCaptureSampleBufferAttachmentKey_MetadataDictionary");
	CFStringRef *seq_key = dlsym(RTLD_DEFAULT, "kFigCaptureStreamMetadata_BracketedCaptureSequenceNumber");
	CFStringRef *pre_key = dlsym(RTLD_DEFAULT, "kFigCaptureStreamMetadata_PreBracketingFrame");
	long long seq = -1;
	bool have_seq = false, pre = false, forward = false;
	id output;

	(void)selector;
	(void)input;
	if (sample_buffer != NULL && md_key != NULL && *md_key != NULL) {
		metadata = CMGetAttachment((CMSampleBufferRef)sample_buffer, *md_key, NULL);
	}
	if (metadata != NULL && CFGetTypeID(metadata) == CFDictionaryGetTypeID()) {
		CFTypeRef sv = CFDictionaryGetValue(metadata, seq_key != NULL && *seq_key != NULL ? *seq_key : CFSTR("BracketedCaptureSequenceNumber"));
		CFTypeRef pv = CFDictionaryGetValue(metadata, pre_key != NULL && *pre_key != NULL ? *pre_key : CFSTR("PreBracketingFrame"));

		if (sv != NULL && CFGetTypeID(sv) == CFNumberGetTypeID()) {
			have_seq = true;
			CFNumberGetValue((CFNumberRef)sv, kCFNumberLongLongType, &seq);
		}
		if (pv != NULL && CFGetTypeID(pv) == CFBooleanGetTypeID()) {
			pre = CFBooleanGetValue((CFBooleanRef)pv);
		}
	}
	if (!have_seq || pre || seq == 0) {
		forward = true;         /* the pre-bracket frame, or no numbering to go by */
	}
	if (forward) {
		sent++;
		if (n <= 40) {
			say("hakios: mediaserverd: fix_362: BWUBNode bypass #%u forwards seq=%lld pre=%d meta=%s sent=%u\n",
			    n, seq, pre ? 1 : 0, metadata != NULL ? "yes" : "no", sent);
		}
		output = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("output"));
		if (output != NULL) {
			((void (*)(id, SEL, void *))objc_msgSend)(output, sel_registerName("emitSampleBuffer:"), sample_buffer);
		} else {
			say("hakios: mediaserverd: fix_362: BWUBNode bypass output is nil\n");
		}
	} else if (n <= 40) {
		say("hakios: mediaserverd: fix_362: BWUBNode bypass #%u skips seq=%lld pre=%d meta=%s\n",
		    n, seq, pre ? 1 : 0, metadata != NULL ? "yes" : "no");
	}
}

static void
fix361_filter_render(id self, SEL selector, void *sample_buffer, id input)
{
	static unsigned count;
	unsigned n = ++count;

	if (n <= 40) fix361_say_render("BWStillImageFilterNode", "enter", self, n, sample_buffer);
	if (fix361_filter_original != NULL) {
		((void (*)(id, SEL, void *, id))fix361_filter_original)(self, selector, sample_buffer, input);
	}
	if (n <= 40) fix361_say_render("BWStillImageFilterNode", "exit", self, n, sample_buffer);
}

static void
fix363_say_dict_keys(const char *tag, CFDictionaryRef dict, unsigned max)
{
	static unsigned said;
	unsigned count, i = 0;
	const void **keys;

	if (dict == NULL || CFGetTypeID(dict) != CFDictionaryGetTypeID() || said >= 3) {
		return;
	}
	said++;
	count = (unsigned)CFDictionaryGetCount(dict);
	keys = malloc(sizeof(*keys) * (count > max ? max : count));
	if (keys == NULL) {
		return;
	}
	CFDictionaryGetKeysAndValues(dict, keys, NULL);
	say("hakios: mediaserverd: fix_363: %s has %u keys:", tag, count);
	for (i = 0; i < count && i < max; i++) {
		char key[96] = "?";
		if (keys[i] != NULL && CFGetTypeID(keys[i]) == CFStringGetTypeID()) {
			CFStringGetCString((CFStringRef)keys[i], key, sizeof(key), kCFStringEncodingUTF8);
		}
		say(" %s", key);
	}
	say("\n");
	free(keys);
}

static void
fix363_say_attachments(void *sample_buffer)
{
	static unsigned said;
	CFStringRef *md_key = dlsym(RTLD_DEFAULT, "kFigCaptureSampleBufferAttachmentKey_MetadataDictionary");
	CFDictionaryRef metadata;
	CFDictionaryRef *(*copy_attachments)(CFAllocatorRef, CMSampleBufferRef, int) =
	    dlsym(RTLD_DEFAULT, "CMCopyDictionaryOfAttachments");
	CVImageBufferRef image = sample_buffer != NULL ? CMSampleBufferGetImageBuffer((CMSampleBufferRef)sample_buffer) : NULL;
	unsigned fourcc = image != NULL ? CVPixelBufferGetPixelFormatType(image) : 0;
	char tag[160];

	if (said >= 4) {
		return;
	}
	said++;
	say("hakios: mediaserverd: fix_363: encoder input #%u fmt=%c%c%c%c %zux%zu sb=%p\n", said,
	    (fourcc >> 24) & 0xff, (fourcc >> 16) & 0xff, (fourcc >> 8) & 0xff, fourcc & 0xff,
	    image != NULL ? CVPixelBufferGetWidth(image) : 0, image != NULL ? CVPixelBufferGetHeight(image) : 0,
	    sample_buffer);
	if (copy_attachments != NULL && sample_buffer != NULL) {
		CFDictionaryRef att = copy_attachments(NULL, (CMSampleBufferRef)sample_buffer, 1);
		snprintf(tag, sizeof(tag), "sample buffer attachments");
		fix363_say_dict_keys(tag, att, 32);
		if (att != NULL) CFRelease(att);
	}
	if (sample_buffer != NULL && md_key != NULL && *md_key != NULL) {
		metadata = CMGetAttachment((CMSampleBufferRef)sample_buffer, *md_key, NULL);
		snprintf(tag, sizeof(tag), "metadata dictionary");
		fix363_say_dict_keys(tag, metadata, 64);
	}
	{
		CFStringRef keys[] = { CFSTR("StillImageCaptureFrameMetadata"), CFSTR("StillImageCaptureSettings"),
		    CFSTR("StillImageCaptureFrameFlags"), CFSTR("StillImageCaptureType"),
		    CFSTR("kFigCaptureSampleBufferAttachmentKey_StillImageCaptureFrameMetadata") };
		unsigned j;
		for (j = 0; j < sizeof(keys) / sizeof(keys[0]); j++) {
			CFTypeRef v = sample_buffer != NULL ? CMGetAttachment((CMSampleBufferRef)sample_buffer, keys[j], NULL) : NULL;
			say("hakios: mediaserverd: fix_363: encoder attachment %s=%s\n", j == 0 ? "StillImageCaptureFrameMetadata" :
			    j == 1 ? "StillImageCaptureSettings" : j == 2 ? "StillImageCaptureFrameFlags" :
			    j == 3 ? "StillImageCaptureType" : "kFig...FrameMetadata", v != NULL ? "yes" : "no");
		}
	}
}

static void
fix361_encoder_render(id self, SEL selector, void *sample_buffer, id input)
{
	static unsigned count;
	unsigned n = ++count;

	if (n <= 40) fix361_say_render("BWPhotoEncoderNode", "enter", self, n, sample_buffer);
	fix363_say_attachments(sample_buffer);
	if (fix361_encoder_original != NULL) {
		((void (*)(id, SEL, void *, id))fix361_encoder_original)(self, selector, sample_buffer, input);
	}
	if (n <= 40) fix361_say_render("BWPhotoEncoderNode", "exit", self, n, sample_buffer);
}

static IMP fix363_encoder_error_original;

/* fix_365: BWNodeError is not an NSError - it has no -domain/-code/-localizedDescription.
 * Calling those selectors from our own hook crashed cameracaptured on every photograph.
 * Probe selectors defensively and fall back to -description / -errorCode. */
static const char *
fix365_err_summary(id error, char *buf, size_t size)
{
	const char *cls = error != nil ? object_getClassName(error) : "nil";
	const char *domain = NULL, *desc = NULL, *p;
	long code = 0, error_code = -123456789;
	id obj;
	BOOL responds;
	SEL rsel = sel_registerName("respondsToSelector:");

	if (error == nil) {
		snprintf(buf, size, "(nil)");
		return buf;
	}
	responds = ((BOOL (*)(id, SEL, SEL))objc_msgSend)(error, rsel, sel_registerName("domain"));
	if (responds) {
		obj = ((id (*)(id, SEL))objc_msgSend)(error, sel_registerName("domain"));
		p = obj != nil ? ((const char *(*)(id, SEL))objc_msgSend)(obj, sel_registerName("UTF8String")) : NULL;
		if (p != NULL) domain = p;
	}
	responds = ((BOOL (*)(id, SEL, SEL))objc_msgSend)(error, rsel, sel_registerName("localizedDescription"));
	if (responds) {
		obj = ((id (*)(id, SEL))objc_msgSend)(error, sel_registerName("localizedDescription"));
		p = obj != nil ? ((const char *(*)(id, SEL))objc_msgSend)(obj, sel_registerName("UTF8String")) : NULL;
		if (p != NULL) desc = p;
	}
	if (desc == NULL) {
		obj = ((id (*)(id, SEL))objc_msgSend)(error, sel_registerName("description"));
		p = obj != nil ? ((const char *(*)(id, SEL))objc_msgSend)(obj, sel_registerName("UTF8String")) : NULL;
		if (p != NULL) desc = p;
	}
	responds = ((BOOL (*)(id, SEL, SEL))objc_msgSend)(error, rsel, sel_registerName("code"));
	if (responds) code = ((long (*)(id, SEL))objc_msgSend)(error, sel_registerName("code"));
	responds = ((BOOL (*)(id, SEL, SEL))objc_msgSend)(error, rsel, sel_registerName("errorCode"));
	if (responds) error_code = ((long (*)(id, SEL))objc_msgSend)(error, sel_registerName("errorCode"));
	if (domain != NULL) {
		snprintf(buf, size, "%s code=%ld (%s)", domain, code, desc != NULL ? desc : "(no desc)");
	} else {
		snprintf(buf, size, "%s errorCode=%ld (%s)", cls, error_code, desc != NULL ? desc : "(no desc)");
	}
	return buf;
}

static void
fix363_encoder_error(id self, SEL selector, id error, id input)
{
	char text[384];
	static unsigned said;

	if (said < 8) {
		said++;
		say("hakios: mediaserverd: fix_365: BWPhotoEncoderNode handleNodeError %s input=%p\n",
		    fix365_err_summary(error, text, sizeof(text)), input);
	}
	if (fix363_encoder_error_original != NULL) {
		((void (*)(id, SEL, id, id))fix363_encoder_error_original)(self, selector, error, input);
	}
}

static void
fix363_sink_render(id self, SEL selector, void *sample_buffer, id input)
{
	static unsigned count;
	unsigned n = ++count;

	if (n <= 40) fix361_say_render("BWStillImageSampleBufferSinkNode", "enter", self, n, sample_buffer);
	if (fix363_sink_original != NULL) {
		((void (*)(id, SEL, void *, id))fix363_sink_original)(self, selector, sample_buffer, input);
	}
	if (n <= 40) fix361_say_render("BWStillImageSampleBufferSinkNode", "exit", self, n, sample_buffer);
}

static void
fix361_meteor_render(id self, SEL selector, void *sample_buffer, id input)
{
	static unsigned count;
	unsigned n = ++count;

	if (n <= 40) fix361_say_render("BWMeteorHeadroomNode", "enter", self, n, sample_buffer);
	if (fix361_meteor_original != NULL) {
		((void (*)(id, SEL, void *, id))fix361_meteor_original)(self, selector, sample_buffer, input);
	}
	if (n <= 40) fix361_say_render("BWMeteorHeadroomNode", "exit", self, n, sample_buffer);
}

static IMP fix364_delegate_sbuf, fix364_delegate_input, fix364_delegate_buffer;
static IMP fix364_ctrl_process, fix364_ctrl_process_sbuf;
static IMP fix364_ctrl_new_input, fix364_ctrl_cancel, fix364_ctrl_reset;

static const char *
fix364_err_text(id error, long *code_out, const char **domain_out)
{
	static char text[384];

	if (code_out != NULL) *code_out = 0;
	if (domain_out != NULL) *domain_out = "?";
	return fix365_err_summary(error, text, sizeof(text));
}

static void
fix364_delegate_sbuf_fn(id self, SEL selector, id controller, void *sample_buffer, int type, id input, id error)
{
	static unsigned said;
	unsigned n = ++said;
	CVImageBufferRef image = sample_buffer != NULL ? CMSampleBufferGetImageBuffer((CMSampleBufferRef)sample_buffer) : NULL;
	unsigned fourcc = image != NULL ? CVPixelBufferGetPixelFormatType(image) : 0;

	if (n <= 16) {
		const char *et = fix364_err_text(error, NULL, NULL);
		say("hakios: mediaserverd: fix_364: encoder delegate finish #%u controller=%p sbuf=%p fmt=%c%c%c%c %zux%zu type=%d input=%p err=%s\n",
		    n, controller, sample_buffer, (fourcc >> 24) & 0xff, (fourcc >> 16) & 0xff, (fourcc >> 8) & 0xff,
		    fourcc & 0xff, image != NULL ? CVPixelBufferGetWidth(image) : 0,
		    image != NULL ? CVPixelBufferGetHeight(image) : 0, type, input, et);
	}
	if (fix364_delegate_sbuf != NULL) {
		((void (*)(id, SEL, id, void *, int, id, id))fix364_delegate_sbuf)(self, selector, controller, sample_buffer, type, input, error);
	}
}

static void
fix364_delegate_input_fn(id self, SEL selector, id controller, id error)
{
	static unsigned said;
	unsigned n = ++said;

	if (n <= 16) {
		say("hakios: mediaserverd: fix_364: encoder delegate input-done #%u controller=%p err=%s\n",
		    n, controller, fix364_err_text(error, NULL, NULL));
	}
	if (fix364_delegate_input != NULL) {
		((void (*)(id, SEL, id, id))fix364_delegate_input)(self, selector, controller, error);
	}
}

static void *
fix364_delegate_buffer_fn(id self, SEL selector, id controller, id input, unsigned int type)
{
	static unsigned said;
	unsigned n = ++said;
	void *buf = NULL;

	if (fix364_delegate_buffer != NULL) {
		buf = ((void *(*)(id, SEL, id, id, unsigned int))fix364_delegate_buffer)(self, selector, controller, input, type);
	}
	if (n <= 16) {
		say("hakios: mediaserverd: fix_364: encoder delegate new-buffer #%u controller=%p input=%p type=%u -> %p\n",
		    n, controller, input, type, buf);
	}
	return buf;
}

static void
fix364_ctrl_process_fn(id self, SEL selector)
{
	static unsigned said;
	unsigned n = ++said;
	if (n <= 16) say("hakios: mediaserverd: fix_364: encoder controller process enter #%u self=%p\n", n, self);
	if (fix364_ctrl_process != NULL) ((void (*)(id, SEL))fix364_ctrl_process)(self, selector);
	if (n <= 16) say("hakios: mediaserverd: fix_364: encoder controller process exit #%u self=%p\n", n, self);
}

static void
fix364_ctrl_process_sbuf_fn(id self, SEL selector)
{
	static unsigned said;
	unsigned n = ++said;
	if (n <= 16) say("hakios: mediaserverd: fix_364: encoder controller _processSbuf enter #%u self=%p\n", n, self);
	if (fix364_ctrl_process_sbuf != NULL) ((void (*)(id, SEL))fix364_ctrl_process_sbuf)(self, selector);
	if (n <= 16) say("hakios: mediaserverd: fix_364: encoder controller _processSbuf exit #%u self=%p\n", n, self);
}

static void
fix364_ctrl_new_input_fn(id self, SEL selector, id data)
{
	static unsigned said;
	unsigned n = ++said;
	if (n <= 16) say("hakios: mediaserverd: fix_364: encoder controller new-input #%u self=%p data=%p (%s)\n",
	    n, self, data, data != nil ? object_getClassName(data) : "nil");
	if (fix364_ctrl_new_input != NULL) ((void (*)(id, SEL, id))fix364_ctrl_new_input)(self, selector, data);
}

static void
fix364_ctrl_cancel_fn(id self, SEL selector)
{
	static unsigned said;
	unsigned n = ++said;
	if (n <= 16) say("hakios: mediaserverd: fix_364: encoder controller cancel #%u self=%p\n", n, self);
	if (fix364_ctrl_cancel != NULL) ((void (*)(id, SEL))fix364_ctrl_cancel)(self, selector);
}

static void
fix364_ctrl_reset_fn(id self, SEL selector)
{
	static unsigned said;
	unsigned n = ++said;
	if (n <= 16) say("hakios: mediaserverd: fix_364: encoder controller reset #%u self=%p\n", n, self);
	if (fix364_ctrl_reset != NULL) ((void (*)(id, SEL))fix364_ctrl_reset)(self, selector);
}

/* fix_366: BWUBNode rejects captureType 10 (UnifiedBracketing) in its prewarm/settings setup because
 * -[BWUBNodeConfiguration unifiedBracketingFusionSupportEnabled] comes back NO on this port.  Force it
 * YES (raphael has no UB ISP, fix_362 already bypasses BWUBNode frame handling) and add diagnostics
 * around the encoder controller input path. */
static IMP fix366_ub_fusion_original, fix366_input_still_original, fix366_request_input_original, fix366_bwub_error_original;

static BOOL
fix366_ub_fusion_support(id self, SEL selector)
{
	static unsigned said;
	BOOL old = NO;

	if (fix366_ub_fusion_original != NULL) {
		old = ((BOOL (*)(id, SEL))fix366_ub_fusion_original)(self, selector);
	}
	if (++said <= 8) {
		say("hakios: mediaserverd: fix_366: BWUBNodeConfiguration unifiedBracketingFusionSupportEnabled was %d -> YES #%u\n", old ? 1 : 0, said);
	}
	return YES;
}

static id
fix366_input_for_still(id self, SEL selector, id settings, id port_type, void *portrait_adjusted, void *sample_buffer, BOOL early)
{
	static unsigned said;
	id original_result;
	id result;

	original_result = fix366_input_still_original != NULL
	    ? ((id (*)(id, SEL, id, id, void *, void *, BOOL))fix366_input_still_original)(self, selector, settings, port_type, portrait_adjusted, sample_buffer, early)
	    : nil;
	result = original_result;
	if (result == nil && settings != nil && port_type != nil) {
		/* fix_370/371: original inputForStillImageSettings returns nil.  Disassembly of
		 * 0x1ae5fac30 shows it builds BWPhotoEncoderControllerInput and then calls
		 * enqueueInputForProcessing:delegate: with the weak delegate at self+0x118 and
		 * the per-request dictionary at self+0x120 (key: captureRequestIdentifier +
		 * "-Original"/"-PortraitAdjusted"); it returns nil when enqueue returns nonzero.
		 * Build the input by calling its real init (direct ABI), register it in the
		 * dictionary, add the sample buffer, then enqueue ourselves with the same
		 * weak delegate and log the enqueue error/state. */
		static IMP fix370_init, fix371_weak_load;
		Class input_cls = objc_getClass("BWPhotoEncoderControllerInput");
		id allocated = nil;
		id built = nil;
		BOOL adjustment = (portrait_adjusted != NULL) ? YES : NO;
		int state = -1;
		BOOL custom = NO;
		id cfg = nil;
		id scfg = nil;
		id pcfg = nil;
		id dict = nil;
		id rid = nil;
		id key = nil;
		id delegate = nil;
		id requested_req = nil;
		id req_queue = nil;
		id state_machine = nil;
		int req_err = 0, sm_before = -99, sm_after = -99;
		int enq = -9999;
		const char *scfg_cls = "(nil)";
		const char *scfg_desc = "(nil)";
		uintptr_t slide = 0;
		if (fix366_input_still_original != NULL) {
			slide = (uintptr_t)fix366_input_still_original - (uintptr_t)0x1ae5fac30UL;
			if (fix370_init == NULL) fix370_init = (IMP)((uintptr_t)0x1ae7c23f4UL + slide);
			if (fix371_weak_load == NULL) fix371_weak_load = (IMP)((uintptr_t)0x1b1ee3ad0UL + slide);
		}
		if (((BOOL (*)(id, SEL, SEL))objc_msgSend)(self, sel_registerName("respondsToSelector:"), sel_registerName("currentState"))) {
			state = ((int (*)(id, SEL))objc_msgSend)(self, sel_registerName("currentState"));
		}
		if (((BOOL (*)(id, SEL, SEL))objc_msgSend)(self, sel_registerName("respondsToSelector:"), sel_registerName("usesCustomProcessingFlow"))) {
			custom = ((BOOL (*)(id, SEL))objc_msgSend)(self, sel_registerName("usesCustomProcessingFlow"));
		}
		if (((BOOL (*)(id, SEL, SEL))objc_msgSend)(self, sel_registerName("respondsToSelector:"), sel_registerName("configuration"))) {
			cfg = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("configuration"));
		}
		if (cfg != nil && ((BOOL (*)(id, SEL, SEL))objc_msgSend)(cfg, sel_registerName("respondsToSelector:"), sel_registerName("sensorConfigurationsByPortType"))) {
			scfg = ((id (*)(id, SEL))objc_msgSend)(cfg, sel_registerName("sensorConfigurationsByPortType"));
		}
		if (scfg != nil && ((BOOL (*)(id, SEL, SEL))objc_msgSend)(scfg, sel_registerName("respondsToSelector:"), sel_registerName("objectForKeyedSubscript:"))) {
			pcfg = ((id (*)(id, SEL, id))objc_msgSend)(scfg, sel_registerName("objectForKeyedSubscript:"), port_type);
		}
		if (scfg != nil) {
			scfg_cls = object_getClassName(scfg);
			if (((BOOL (*)(id, SEL, SEL))objc_msgSend)(scfg, sel_registerName("respondsToSelector:"), sel_registerName("description"))) {
				id d = ((id (*)(id, SEL))objc_msgSend)(scfg, sel_registerName("description"));
				if (d != nil && ((BOOL (*)(id, SEL, SEL))objc_msgSend)(d, sel_registerName("respondsToSelector:"), sel_registerName("UTF8String"))) {
					const char *p = ((const char *(*)(id, SEL))objc_msgSend)(d, sel_registerName("UTF8String"));
					if (p != NULL) scfg_desc = p;
				}
			}
		}
		if (input_cls != Nil && fix370_init != NULL) {
			allocated = ((id (*)(id, SEL))objc_msgSend)((id)input_cls, sel_registerName("alloc"));
			if (allocated != nil) {
				built = ((id (*)(id, id, id, BOOL))fix370_init)(allocated, settings, port_type, adjustment);
			}
		}
		if (built != nil) {
			if (sample_buffer != NULL) {
				((void (*)(id, SEL, id))objc_msgSend)(built, sel_registerName("addSampleBuffer:"), (id)sample_buffer);
			}
			if (((BOOL (*)(id, SEL, SEL))objc_msgSend)(settings, sel_registerName("respondsToSelector:"), sel_registerName("requestedSettings"))) {
				id req = ((id (*)(id, SEL))objc_msgSend)(settings, sel_registerName("requestedSettings"));
				if (req != nil && ((BOOL (*)(id, SEL, SEL))objc_msgSend)(req, sel_registerName("respondsToSelector:"), sel_registerName("captureRequestIdentifier"))) {
					rid = ((id (*)(id, SEL))objc_msgSend)(req, sel_registerName("captureRequestIdentifier"));
				}
			}
			if (rid != nil && ((BOOL (*)(id, SEL, SEL))objc_msgSend)(rid, sel_registerName("respondsToSelector:"), sel_registerName("stringByAppendingString:"))) {
				Class nsstr = objc_getClass("NSString");
				id suffix = nsstr != Nil
				    ? ((id (*)(id, SEL, const char *))objc_msgSend)((id)nsstr, sel_registerName("stringWithUTF8String:"),
				        adjustment ? "-PortraitAdjusted" : "-Original")
				    : nil;
				if (suffix != nil) {
					key = ((id (*)(id, SEL, id))objc_msgSend)(rid, sel_registerName("stringByAppendingString:"), suffix);
				}
			}
			dict = *(id *)((char *)self + 0x120);
			if (dict != nil && key != nil) {
				((void (*)(id, SEL, id, id))objc_msgSend)(dict, sel_registerName("setObject:forKeyedSubscript:"), built, key);
			}
			if (fix371_weak_load != NULL) {
				delegate = ((id (*)(void *))fix371_weak_load)((char *)self + 0x118);
			}
			enq = ((int (*)(id, SEL, id, id))objc_msgSend)(self, sel_registerName("enqueueInputForProcessing:delegate:"), built, delegate);
			if (enq != 0) {
				/* fix_372: controller's configuration sensorConfigurationsByPortType lookup
				 * fails (-12780) on this port.  Replicate what enqueue does after that
				 * check: call requestForInput:delegate:errOut:, add the request to the
				 * queue at self+0x28, and wake the state machine (state 1 -> 2) at
				 * self+0x20. */
				req_err = 0;
				requested_req = ((id (*)(id, SEL, id, id, int *))objc_msgSend)(self,
				    sel_registerName("requestForInput:delegate:errOut:"), built, delegate, &req_err);
				if (requested_req != nil) {
					req_queue = *(id *)((char *)self + 0x28);
					state_machine = *(id *)((char *)self + 0x20);
					if (req_queue != nil && ((BOOL (*)(id, SEL, SEL))objc_msgSend)(req_queue, sel_registerName("respondsToSelector:"), sel_registerName("addObject:"))) {
						((void (*)(id, SEL, id))objc_msgSend)(req_queue, sel_registerName("addObject:"), requested_req);
					}
					if (state_machine != nil && ((BOOL (*)(id, SEL, SEL))objc_msgSend)(state_machine, sel_registerName("respondsToSelector:"), sel_registerName("currentState"))) {
						sm_before = ((int (*)(id, SEL))objc_msgSend)(state_machine, sel_registerName("currentState"));
					}
					if (state_machine != nil && sm_before == 1 && ((BOOL (*)(id, SEL, SEL))objc_msgSend)(state_machine, sel_registerName("respondsToSelector:"), sel_registerName("transitionToState:"))) {
						((void (*)(id, SEL, int))objc_msgSend)(state_machine, sel_registerName("transitionToState:"), 2);
					}
					if (state_machine != nil && ((BOOL (*)(id, SEL, SEL))objc_msgSend)(state_machine, sel_registerName("respondsToSelector:"), sel_registerName("currentState"))) {
						sm_after = ((int (*)(id, SEL))objc_msgSend)(state_machine, sel_registerName("currentState"));
					}
				}
				say("hakios: mediaserverd: fix_372: bypass req=%p reqErr=%d queue=%p count=%lu sm=%p state=%d->%d\n",
				    requested_req, req_err, req_queue,
				    (unsigned long)(req_queue != nil && ((BOOL (*)(id, SEL, SEL))objc_msgSend)(req_queue, sel_registerName("respondsToSelector:"), sel_registerName("count"))
				        ? ((unsigned long (*)(id, SEL))objc_msgSend)(req_queue, sel_registerName("count")) : 0),
				    state_machine, sm_before, sm_after);
			}
			((id (*)(id, SEL))objc_msgSend)(built, sel_registerName("autorelease"));
			result = built;
		}
		say("hakios: mediaserverd: fix_370: manual input cls=%p initImp=%p alloc=%p built=%p sbuf=%p adjust=%d -> %p\n",
		    (void *)input_cls, (void *)fix370_init, allocated, built, sample_buffer, adjustment ? 1 : 0, result);
		say("hakios: mediaserverd: fix_371: state=%d custom=%d cfg=%p scfg=%p pcfg=%p dict=%p key=%p delegate=%p enq=%d early=%d\n",
		    state, custom ? 1 : 0, cfg, scfg, pcfg, dict, key, delegate, enq, early ? 1 : 0);
		say("hakios: mediaserverd: fix_372: scfg cls=%s desc=%.360s\n", scfg_cls, scfg_desc);
	}
	if (++said <= 24) {
		const char *pt = "?";
		id cap = nil;
		id stream = nil;
		const char *scls = "(nil)";
		const char *ccls = "(nil)";
		if (port_type != nil && ((BOOL (*)(id, SEL, SEL))objc_msgSend)(port_type, sel_registerName("respondsToSelector:"), sel_registerName("UTF8String"))) {
			const char *p = ((const char *(*)(id, SEL))objc_msgSend)(port_type, sel_registerName("UTF8String"));
			if (p != NULL) pt = p;
		}
		if (settings != nil) {
			scls = object_getClassName(settings);
			cap = ((id (*)(id, SEL))objc_msgSend)(settings, sel_registerName("captureSettings"));
			if (cap != nil) {
				ccls = object_getClassName(cap);
				if (port_type != nil) {
					stream = ((id (*)(id, SEL, id))objc_msgSend)(cap, sel_registerName("captureStreamSettingsForPortType:"), port_type);
				}
			}
		}
		say("hakios: mediaserverd: fix_369: inputForStill #%u self=%p settings=%p cls=%s cap=%p capCls=%s port=%s stream=%p early=%d orig=%p -> %p\n",
		    said, self, settings, scls, cap, ccls, pt, stream, early ? 1 : 0, original_result, result);
	}
	return result;
}

static id
fix366_request_for_input(id self, SEL selector, id input, id delegate, int *err_out)
{
	static unsigned said;
	id result;
	int err = 0;

	result = fix366_request_input_original != NULL
	    ? ((id (*)(id, SEL, id, id, int *))fix366_request_input_original)(self, selector, input, delegate, err_out)
	    : nil;
	if (err_out != NULL) err = *err_out;
	if (++said <= 16) {
		say("hakios: mediaserverd: fix_366: controller requestForInput #%u self=%p input=%p delegate=%p -> %p err=%d\n",
		    said, self, input, delegate, result, err);
	}
	return result;
}

static void
fix366_bwub_error(id self, SEL selector, id error, id input)
{
	char text[384];
	static unsigned said;

	if (++said <= 8) {
		say("hakios: mediaserverd: fix_366: BWUBNode handleNodeError %s input=%p\n",
		    fix365_err_summary(error, text, sizeof(text)), input);
	}
	if (fix366_bwub_error_original != NULL) {
		((void (*)(id, SEL, id, id))fix366_bwub_error_original)(self, selector, error, input);
	}
}

/* fix_367: the -16808 comes from BWUBNode's still-image prewarm block calling
 * _setupProcessingStateWithSettings: with captureType 10 (UnifiedBracketing) while its config says
 * unifiedBracketingFusionSupportEnabled=NO.  fix_362 bypasses all BWUBNode frames anyway, so skip its
 * prewarm and let the rest of the graph (photo encoder prewarm included) run. */
static IMP fix367_encoder_prewarm_original;

static void
fix367_bwub_prewarm(id self, SEL selector, id settings, id resource_config, id input)
{
	static unsigned said;
	if (++said <= 8) {
		say("hakios: mediaserverd: fix_367: BWUBNode prewarm skipped #%u self=%p settings=%p\n", said, self, settings);
	}
	(void)selector; (void)resource_config; (void)input;
}

static void
fix367_encoder_prewarm(id self, SEL selector, id settings, id resource_config, id input)
{
	static unsigned said;
	unsigned n = ++said;
	if (n <= 8) say("hakios: mediaserverd: fix_367: BWPhotoEncoderNode prewarm enter #%u self=%p settings=%p\n", n, self, settings);
	if (fix367_encoder_prewarm_original != NULL) {
		((void (*)(id, SEL, id, id, id))fix367_encoder_prewarm_original)(self, selector, settings, resource_config, input);
	}
	if (n <= 8) say("hakios: mediaserverd: fix_367: BWPhotoEncoderNode prewarm exit #%u\n", n);
}

/* fix_368: BWStillImageProcessorControllerInput's -initWithSettings:portType: returns nil when
 * -[BWStillImageCaptureSettings captureStreamSettingsForPortType:] finds no stream whose portType
 * equals the one asked for: inputForStillImageSettings then returns nil and the photograph dies with
 * BWNodeError -16800 before the encoder ever runs.  Log what stream settings the capture settings do
 * hold, and fall back to the first one so the encoder input can be made and the photograph encoded. */
static IMP fix368_stream_original;
static const char *
fix368_cstr(id object)
{
	SEL sel = sel_registerName("UTF8String");
	if (object == nil) return "(nil)";
	if (((bool (*)(id, SEL, SEL))objc_msgSend)(object, sel_registerName("respondsToSelector:"), sel)) {
		const char *s = ((const char *(*)(id, SEL))objc_msgSend)(object, sel);
		if (s != NULL) return s;
	}
	return "(obj)";
}
static id
fix368_stream_settings_for_port(id self, SEL selector, id port_type)
{
	static unsigned said;
	id result = fix368_stream_original != NULL
	    ? ((id (*)(id, SEL, id))fix368_stream_original)(self, selector, port_type)
	    : nil;
	if (result == nil) {
		id array = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("captureStreamSettings"));
		unsigned long n = array != NULL ? ((unsigned long (*)(id, SEL))objc_msgSend)(array, sel_registerName("count")) : 0;
		if (++said <= 40) {
			say("hakios: mediaserverd: fix_368: no stream settings for portType=%s self=%p array=%p n=%lu\n",
			    fix368_cstr(port_type), self, array, n);
			for (unsigned long i = 0; i < n && i < 8; i++) {
				id stream = ((id (*)(id, SEL, unsigned long))objc_msgSend)(array, sel_registerName("objectAtIndex:"), i);
				id pt = stream != NULL ? ((id (*)(id, SEL))objc_msgSend)(stream, sel_registerName("portType")) : nil;
				say("hakios: mediaserverd: fix_368:   [%lu] cls=%s port=%s\n", i,
				    stream != NULL ? object_getClassName(stream) : "(nil)", fix368_cstr(pt));
			}
		}
		if (n > 0) {
			result = ((id (*)(id, SEL, unsigned long))objc_msgSend)(array, sel_registerName("objectAtIndex:"), 0);
			if (said <= 40 && result != nil) {
				id pt = ((id (*)(id, SEL))objc_msgSend)(result, sel_registerName("portType"));
				say("hakios: mediaserverd: fix_368: fallback -> [0] cls=%s port=%s\n",
				    object_getClassName(result), fix368_cstr(pt));
			}
		}
	}
	return result;
}

static void
fix364_hook_method(Class cls, const char *name, SEL sel, IMP *original, IMP replacement)
{
	Method m = class_getInstanceMethod(cls, sel);
	if (m == NULL) {
		say("hakios: mediaserverd: fix_364: %s has no %s\n", name, sel_getName(sel));
		return;
	}
	if (original != NULL) {
		*original = method_getImplementation(m);
	}
	class_replaceMethod(cls, sel, replacement, method_getTypeEncoding(m));
	say("hakios: mediaserverd: fix_364: %s %s replaced original=%p\n", name, sel_getName(sel), original != NULL ? *original : NULL);
}

static void
fix361_say_methods(const char *name, Class cls)
{
	unsigned count = 0, i;
	Method *methods = class_copyMethodList(cls, &count);

	say("hakios: mediaserverd: fix_361: %s own methods=%u\n", name, count);
	for (i = 0; methods != NULL && i < count && i < 140; i++) {
		say("hakios: mediaserverd: fix_361:   %s %s\n", name, sel_getName(method_getName(methods[i])));
	}
	if (methods != NULL) {
		free(methods);
	}
}

static void
fix361_hook_render(Class cls, const char *name, IMP *original, IMP replacement)
{
	SEL sel = sel_registerName("renderSampleBuffer:forInput:");
	Method method = class_getInstanceMethod(cls, sel);

	if (method == NULL) {
		say("hakios: mediaserverd: fix_361: %s has no renderSampleBuffer:forInput:\n", name);
		return;
	}
	*original = method_getImplementation(method);
	class_replaceMethod(cls, sel, replacement, method_getTypeEncoding(method));
	say("hakios: mediaserverd: fix_361: %s renderSampleBuffer:forInput: replaced original=%p\n", name, *original);
}

static void
install_bw_diag(void)
{
	static bool done;
	Class ub, flt, enc;

	if (done) {
		return;
	}
	ub = objc_getClass("BWUBNode");
	if (ub == Nil) {
		return;
	}
	done = true;
	fix361_say_methods("BWUBNode", ub);
	fix361_hook_render(ub, "BWUBNode", &fix361_bwub_original, (IMP)fix361_bwub_render);
	fix364_hook_method(ub, "BWUBNode", sel_registerName("handleNodeError:forInput:"),
	    &fix366_bwub_error_original, (IMP)fix366_bwub_error);
	fix364_hook_method(ub, "BWUBNode", sel_registerName("handleStillImagePrewarmWithSettings:resourceConfig:forInput:"),
	    NULL, (IMP)fix367_bwub_prewarm);
	{
		Class ubcfg = objc_getClass("BWUBNodeConfiguration");
		if (ubcfg != Nil) {
			fix364_hook_method(ubcfg, "BWUBNodeConfiguration", sel_registerName("unifiedBracketingFusionSupportEnabled"),
			    &fix366_ub_fusion_original, (IMP)fix366_ub_fusion_support);
		} else {
			say("hakios: mediaserverd: fix_366: BWUBNodeConfiguration class missing\n");
		}
	}
	flt = objc_getClass("BWStillImageFilterNode");
	if (flt != Nil) {
		fix361_hook_render(flt, "BWStillImageFilterNode", &fix361_filter_original, (IMP)fix361_filter_render);
	}
	enc = objc_getClass("BWPhotoEncoderNode");
	if (enc != Nil) {
		fix361_hook_render(enc, "BWPhotoEncoderNode", &fix361_encoder_original, (IMP)fix361_encoder_render);
		fix361_say_methods("BWPhotoEncoderNode", enc);
		{
			SEL esel = sel_registerName("handleNodeError:forInput:");
			Method em = class_getInstanceMethod(enc, esel);
			if (em != NULL) {
				fix363_encoder_error_original = method_getImplementation(em);
				class_replaceMethod(enc, esel, (IMP)fix363_encoder_error, method_getTypeEncoding(em));
				say("hakios: mediaserverd: fix_363: BWPhotoEncoderNode handleNodeError replaced original=%p\n",
				    fix363_encoder_error_original);
			}
		}
		fix364_hook_method(enc, "BWPhotoEncoderNode", sel_registerName("processorController:didFinishProcessingSampleBuffer:type:processorInput:err:"),
		    &fix364_delegate_sbuf, (IMP)fix364_delegate_sbuf_fn);
		fix364_hook_method(enc, "BWPhotoEncoderNode", sel_registerName("processorController:didFinishProcessingInput:err:"),
		    &fix364_delegate_input, (IMP)fix364_delegate_input_fn);
		{
			Class nerr = objc_getClass("BWNodeError");
			if (nerr != Nil) fix361_say_methods("BWNodeError", nerr);
		}
		fix364_hook_method(enc, "BWPhotoEncoderNode", sel_registerName("processorController:newOutputPixelBufferForProcessorInput:type:"),
		    &fix364_delegate_buffer, (IMP)fix364_delegate_buffer_fn);
		fix364_hook_method(enc, "BWPhotoEncoderNode", sel_registerName("handleStillImagePrewarmWithSettings:resourceConfig:forInput:"),
		    &fix367_encoder_prewarm_original, (IMP)fix367_encoder_prewarm);
	}
	{
		Class hr = objc_getClass("BWMeteorHeadroomNode");
		if (hr != Nil) {
			fix361_hook_render(hr, "BWMeteorHeadroomNode", &fix361_meteor_original, (IMP)fix361_meteor_render);
		}
	}
	{
		Class ctrl = objc_getClass("BWPhotoEncoderController");
		if (ctrl != Nil) {
			fix361_say_methods("BWPhotoEncoderController", ctrl);
			fix364_hook_method(ctrl, "BWPhotoEncoderController", sel_registerName("process"),
			    &fix364_ctrl_process, (IMP)fix364_ctrl_process_fn);
			fix364_hook_method(ctrl, "BWPhotoEncoderController", sel_registerName("_processSbuf"),
			    &fix364_ctrl_process_sbuf, (IMP)fix364_ctrl_process_sbuf_fn);
			fix364_hook_method(ctrl, "BWPhotoEncoderController", sel_registerName("inputReceivedNewInputData:"),
			    &fix364_ctrl_new_input, (IMP)fix364_ctrl_new_input_fn);
			fix364_hook_method(ctrl, "BWPhotoEncoderController", sel_registerName("cancelProcessing"),
			    &fix364_ctrl_cancel, (IMP)fix364_ctrl_cancel_fn);
			fix364_hook_method(ctrl, "BWPhotoEncoderController", sel_registerName("reset"),
			    &fix364_ctrl_reset, (IMP)fix364_ctrl_reset_fn);
			fix364_hook_method(ctrl, "BWPhotoEncoderController", sel_registerName("inputForStillImageSettings:portType:portraitAdjustedImage:optionalSampleBuffer:forEarlyEncoding:"),
			    &fix366_input_still_original, (IMP)fix366_input_for_still);
			fix364_hook_method(ctrl, "BWPhotoEncoderController", sel_registerName("requestForInput:delegate:errOut:"),
			    &fix366_request_input_original, (IMP)fix366_request_for_input);
		}
	}
	{
		Class captureSettings = objc_getClass("BWStillImageCaptureSettings");
		if (captureSettings != Nil) {
			fix364_hook_method(captureSettings, "BWStillImageCaptureSettings", sel_registerName("captureStreamSettingsForPortType:"),
			    &fix368_stream_original, (IMP)fix368_stream_settings_for_port);
		}
	}
	{
		Class sink = objc_getClass("BWStillImageSampleBufferSinkNode");
		if (sink != Nil) {
			fix361_hook_render(sink, "BWStillImageSampleBufferSinkNode", &fix363_sink_original, (IMP)fix363_sink_render);
		}
	}
}

static bool
is_node(id node, const char *name)
{
	return node != nil && strcmp(object_getClassName(node), name) == 0;
}

/*
 * How long a photograph's encoding took, from the picture handed to the photo encoder node to the one
 * it hands on (HEVC in software, see register_hevc_encoder below: the slowest step of a photograph).
 */
static void
time_photo_encoder(id output, CMSampleBufferRef sample_buffer)
{
	CVImageBufferRef image = CMSampleBufferGetImageBuffer(sample_buffer);
	static uint64_t began;
	static mach_timebase_info_data_t timebase;
	id connection, input;

	if (image == NULL || CVPixelBufferGetWidth(image) < 2000) {
		return;                 /* not a photograph */
	}
	if (is_node(((id (*)(id, SEL))objc_msgSend)(output, sel_registerName("node")), "BWPhotoEncoderNode")) {
		if (began != 0) {
			if (timebase.denom == 0) {
				mach_timebase_info(&timebase);
			}
			say("hakios: mediaserverd: a photograph of %zux%zu encoded in %.0f ms\n", CVPixelBufferGetWidth(image),
			    CVPixelBufferGetHeight(image), (double)(mach_absolute_time() - began) * timebase.numer / timebase.denom / 1e6);
		}
		began = 0;
		return;
	}
	connection = ((id (*)(id, SEL))objc_msgSend)(output, sel_registerName("connection"));
	input = connection != nil ? ((id (*)(id, SEL))objc_msgSend)(connection, sel_registerName("input")) : nil;
	if (input != nil && is_node(((id (*)(id, SEL))objc_msgSend)(input, sel_registerName("node")), "BWPhotoEncoderNode")) {
		began = mach_absolute_time();
		say("hakios: mediaserverd: a photograph enters the photo encoder (%zux%zu)\n", CVPixelBufferGetWidth(image),
		    CVPixelBufferGetHeight(image));
	}
}

/*
 * A node's output given no sample buffer at all, which no node takes: the session's audio source
 * (-[BWAudioSourceNode _generateSamples]), whose audio unit never started here (see audio_source_start
 * above), fills the silence by a timer with buffers it fails to make and emits them all the same --
 * NULL. Live Photo's staging node added that to an array (-[BWIrisStagingNode renderSampleBuffer:forInput:])
 * and mediaserverd died of the NSInvalidArgumentException, every half a minute with Live Photo on, the
 * preview black for a second each time. A NULL is not passed on.
 */
/*
 * fix_373: where does the photograph's picture get lost?
 * A miniature luma map of the big pixel buffer at every graph node: '0' is black, 'f' is white.
 * It shows at one glance whether a node's output holds the whole scene or only an empty band.
 */
static void
fix373_sb_map(CVPixelBufferRef image, char *out, size_t cap)
{
	uint32_t pf = CVPixelBufferGetPixelFormatType(image);
	size_t w = CVPixelBufferGetWidth(image), h = CVPixelBufferGetHeight(image), planes = CVPixelBufferGetPlaneCount(image);
	size_t rb0 = 0, rb1 = 0;
	char map[13 * 9 + 1];
	double sum = 0;
	int k = 0, nz = 0;

	out[0] = 0;
	if ((pf != 0x34323066u && pf != 0x34323076u) || planes < 1 || w == 0 || h == 0 ||
	    CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) {
		snprintf(out, cap, "fmt=%c%c%c%c %zux%zu p=%zu (not 8-bit planar)", pf >> 24, pf >> 16 & 255, pf >> 8 & 255, pf & 255,
		    w, h, planes);
		return;
	}
	rb0 = CVPixelBufferGetBytesPerRowOfPlane(image, 0);
	rb1 = planes > 1 ? CVPixelBufferGetBytesPerRowOfPlane(image, 1) : 0;
	const uint8_t *base = CVPixelBufferGetBaseAddressOfPlane(image, 0);
	for (int r = 0; r < 9; r++) {
		for (int c = 0; c < 12; c++) {
			size_t x = (size_t)((c * 2 + 1) * w / 24), y = (size_t)((r * 2 + 1) * h / 18);

			y = y >= h ? h - 1 : y;
			x = x >= w ? w - 1 : x;
			if (base != NULL) {
				unsigned v = base[y * rb0 + x];

				sum += v;
				if (v > 4) {
					nz++;
				}
				map[k++] = "0123456789abcdef"[v >> 4];
			} else {
				map[k++] = '?';
			}
		}
	}
	map[k] = 0;
	CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
	snprintf(out, cap, "p=%zu rb=%zu/%zu mean=%.0f nz=%d/108 map=%s", planes, rb0, rb1, sum / 108.0, nz, map);
}

/*
 * fix_374: why does the preview look turned or shifted?
 * Log every preview-sized image leaving the graph (input to and output of the preview scaler): geometry,
 * a luma sketch, the scaler's live rotation/crop state and pointers to its VideoToolbox sessions; keep
 * the first Y plane of each size so the actual picture can be looked at off-line.
 */
static void
fix374_node_props(const char *tag, id node)
{
	unsigned char *p;

	if (node == NULL) {
		return;
	}
	p = (unsigned char *)node;
	say("hakios: mediaserverd: fix_374: %s %s@%p rot=%d liveRot=%d out=%llux%llu pf=%c%c%c%c crop=%d liveCrop=%d pass=%d livePass=%d flip=%d/%d liveFlip=%d/%d\n",
	    tag, object_getClassName(node), node,
	    *(int *)(p + 0xd0), *(int *)(p + 0xd4),
	    (unsigned long long)*(uint64_t *)(p + 0xf0), (unsigned long long)*(uint64_t *)(p + 0xf8),
	    p[0x103], p[0x102], p[0x101], p[0x100],
	    *(int *)(p + 0x80), *(int *)(p + 0x84), p[0xc9], p[0xca],
	    p[0xd8], p[0xda], p[0xd9], p[0xdb]);
	say("hakios: mediaserverd: fix_374: %s %s@%p rotS=%p rsRot=%d rsFlip=%d/%d trS=%p intPool=%p exif=%d\n",
	    tag, object_getClassName(node), node,
	    *(void **)(p + 0x130), *(int *)(p + 0x138), p[0x13c], p[0x13d],
	    *(void **)(p + 0x150), *(void **)(p + 0x158), *(int *)(p + 0x148));
}

static void
fix374_attachments(CVPixelBufferRef image)
{
	static bool said;
	CFDictionaryRef attachments;
	CFStringRef desc;
	char text[220];

	if (said) {
		return;
	}
	said = true;
	attachments = CVBufferCopyAttachments(image, kCVAttachmentMode_ShouldPropagate);
	if (attachments == NULL) {
		say("hakios: mediaserverd: fix_374: attachments none\n");
		return;
	}
	desc = CFCopyDescription(attachments);
	text[0] = 0;
	if (desc != NULL) {
		CFStringGetCString(desc, text, sizeof(text), kCFStringEncodingUTF8);
		CFRelease(desc);
	}
	CFRelease(attachments);
	say("hakios: mediaserverd: fix_374: attachments %s\n", text);
}

static void
fix374_dump_y(CVPixelBufferRef image)
{
	static struct { size_t w, h; } dumped[4];
	static unsigned ndump;
	size_t w = CVPixelBufferGetWidth(image), h = CVPixelBufferGetHeight(image);
	size_t rb, y;
	uint32_t pf = CVPixelBufferGetPixelFormatType(image);
	const uint8_t *base;
	char path[96];
	int fd;
	unsigned i;

	if (!hakios_debug_enabled())
		return;
	if (CVPixelBufferGetPlaneCount(image) < 1 || (pf != 0x34323066u && pf != 0x34323076u)) {
		return;
	}
	for (i = 0; i < ndump; i++) {
		if (dumped[i].w == w && dumped[i].h == h) {
			return;
		}
	}
	if (ndump >= sizeof(dumped) / sizeof(dumped[0])) {
		return;
	}
	if (CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) {
		return;
	}
	rb = CVPixelBufferGetBytesPerRowOfPlane(image, 0);
	base = CVPixelBufferGetBaseAddressOfPlane(image, 0);
	if (base == NULL) {
		CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
		return;
	}
	snprintf(path, sizeof(path), "/private/var/tmp/hakios_preview_%ux%u_y.raw", (unsigned)w, (unsigned)h);
	fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd >= 0) {
		bool ok = true;

		for (y = 0; y < h && ok; y++) {
			size_t off = 0;

			while (off < rb) {
				ssize_t n = write(fd, base + y * rb + off, rb - off);

				if (n <= 0) {
					ok = false;
					break;
				}
				off += (size_t)n;
			}
		}
		close(fd);
		if (ok) {
			dumped[ndump].w = w;
			dumped[ndump].h = h;
			ndump++;
			say("hakios: mediaserverd: fix_374: dumpY %s w=%zu h=%zu rb=%zu\n", path, w, h, rb);
		}
	}
	CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
}

static void
fix374_emit_probe(id self, CMSampleBufferRef sample_buffer)
{
	static struct { Class cls; size_t w, h; unsigned n; } seen[16];
	static unsigned seen_count;
	static id prop_nodes[8];
	static unsigned prop_node_count;
	CVImageBufferRef image = CMSampleBufferGetImageBuffer(sample_buffer);
	size_t w, h, i;
	uint32_t pf;
	id node, conn, inp, dst;
	const char *cname;
	char stats[144];

	if (image == NULL) {
		return;
	}
	w = CVPixelBufferGetWidth(image);
	h = CVPixelBufferGetHeight(image);
	if (w == 0 || h == 0 || w * h < 1300000 || (w >= 2000 && h >= 2000)) {
		return;
	}
	node = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("node"));
	cname = node != NULL ? object_getClassName(node) : "(nil)";
	for (i = 0; i < seen_count; i++) {
		if (seen[i].cls == (node != NULL ? object_getClass(node) : Nil) && seen[i].w == w && seen[i].h == h) {
			if (seen[i].n >= 2) {
				return;
			}
			seen[i].n++;
			break;
		}
	}
	if (i == seen_count) {
		if (seen_count >= sizeof(seen) / sizeof(seen[0])) {
			return;
		}
		seen[seen_count].cls = node != NULL ? object_getClass(node) : Nil;
		seen[seen_count].w = w;
		seen[seen_count].h = h;
		seen[seen_count].n = 1;
		seen_count++;
	}
	conn = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("connection"));
	inp = conn != NULL ? ((id (*)(id, SEL))objc_msgSend)(conn, sel_registerName("input")) : nil;
	dst = inp != NULL ? ((id (*)(id, SEL))objc_msgSend)(inp, sel_registerName("node")) : nil;
	pf = CVPixelBufferGetPixelFormatType(image);
	say("hakios: mediaserverd: fix_374: emit #%u %s@%p (%zux%zu) pf=%c%c%c%c out=%p dst=%s\n",
	    seen_count, cname, node, w, h, pf >> 24, pf >> 16 & 255, pf >> 8 & 255, pf & 255,
	    self, dst != NULL ? object_getClassName(dst) : "(none)");
	fix373_sb_map(image, stats, sizeof(stats));
	say("hakios: mediaserverd: fix_374: map %s out %s\n", cname, stats);
	if (node != NULL && strcmp(cname, "BWPixelTransferNode") == 0) {
		for (i = 0; i < prop_node_count; i++) {
			if (prop_nodes[i] == node) {
				break;
			}
		}
		if (i == prop_node_count && prop_node_count < sizeof(prop_nodes) / sizeof(prop_nodes[0])) {
			prop_nodes[prop_node_count++] = node;
			fix374_node_props("emitNode", node);
		}
	}
	fix374_attachments(image);
	fix374_dump_y(image);
}

/*
 * fix_375: the preview leaves BWPreviewStitcherNode turned sideways: its 1126x2500 canvas has the
 * unrotated 1504x1128 sensor frame stretched over 1126x1504 at row 336, the rest black. The
 * stitcher was given rotation 90 and a matching _outputTransform, so the renderer itself is what
 * drops the rotation here (it applies the transformed bounding box but stretches the raw frame
 * into it). Rebuild the frame upright ourselves in place, before the preview scaler passes it on.
 * The source is the exact band the stitcher produced: stretch back, rotate 90 degrees clockwise,
 * fill the 1126x2500 portrait canvas (uniform scale 2500/1504, center crop of the 1875 wide
 * scaled frame, i.e. 1875 -> 1126).  Only the back camera path (rotation 90, no flip) is handled;
 * the front camera (rotation 270, vertical flip) is logged and dumped for the next round.
 */
#define FIX375_OW 1126
#define FIX375_OH 2500
#define FIX375_BW 1126
#define FIX375_BH 1504
#define FIX375_BY0 336
#define FIX375_UW 563
#define FIX375_UH 1250
#define FIX375_BUVH 752
#define FIX375_BUVY0 168
#define FIX375_Q32 (1LL << 32)

static uint8_t *fix375_band_y;
static uint8_t *fix375_band_uv;

static void
fix375_dump_raw(CVPixelBufferRef image, int rot, int fh, int fv)
{
	static struct { int rot, fh, fv; } done[8];
	static unsigned ndone;
	size_t w = CVPixelBufferGetWidth(image), h = CVPixelBufferGetHeight(image), rb, y;
	uint32_t pf = CVPixelBufferGetPixelFormatType(image);
	const uint8_t *base;
	char path[128];
	int fd;
	unsigned i;

	if (!hakios_debug_enabled())
		return;
	for (i = 0; i < ndone; i++) {
		if (done[i].rot == rot && done[i].fh == fh && done[i].fv == fv) {
			return;
		}
	}
	if (ndone >= sizeof(done) / sizeof(done[0]) || (pf != 0x34323066u && pf != 0x34323076u) ||
	    CVPixelBufferGetPlaneCount(image) < 2) {
		return;
	}
	if (CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) {
		return;
	}
	rb = CVPixelBufferGetBytesPerRowOfPlane(image, 0);
	base = CVPixelBufferGetBaseAddressOfPlane(image, 0);
	if (base != NULL) {
		snprintf(path, sizeof(path), "/private/var/tmp/hakios_preview_stitch_r%d_h%d_v%d_y.raw", rot, fh, fv);
		fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (fd >= 0) {
			bool ok = true;

			for (y = 0; y < h && ok; y++) {
				size_t off = 0;

				while (off < w) {
					ssize_t n = write(fd, base + y * rb + off, w - off);

					if (n <= 0) {
						ok = false;
						break;
					}
					off += (size_t)n;
				}
			}
			close(fd);
			if (ok) {
				done[ndone].rot = rot;
				done[ndone].fh = fh;
				done[ndone].fv = fv;
				ndone++;
				say("hakios: mediaserverd: fix_375: dumpRaw %s w=%zu h=%zu rb=%zu\n", path, w, h, rb);
			}
		}
	}
	CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
}

static inline int64_t
fix375_clampq(int64_t q, int maxindex)
{
	int64_t hi = ((int64_t)maxindex << 32) - 1;

	if (q < 0) {
		return 0;
	}
	return q > hi ? hi : q;
}

static inline int
fix375_bilin(const uint8_t *plane, size_t rb, int w, int h, int64_t xq, int64_t yq)
{
	int ix, iy, t0, t1;
	uint32_t fx, fy;
	const uint8_t *p0, *p1;

	xq = fix375_clampq(xq, w - 1);
	yq = fix375_clampq(yq, h - 1);
	ix = (int)(xq >> 32);
	iy = (int)(yq >> 32);
	fx = (uint32_t)((xq >> 16) & 0xffff);
	fy = (uint32_t)((yq >> 16) & 0xffff);
	p0 = plane + (size_t)iy * rb + ix;
	p1 = p0 + rb;
	t0 = p0[0] + (((int)p0[1] - (int)p0[0]) * (int)fx >> 16);
	t1 = p1[0] + (((int)p1[1] - (int)p1[0]) * (int)fx >> 16);
	return t0 + (((t1 - t0) * (int)fy) >> 16);
}

static inline void
fix375_bilin_uv(const uint8_t *plane, size_t rb, int w, int h, int64_t xq, int64_t yq, int *outu, int *outv)
{
	int ix, iy, u0, u1, v0, v1;
	uint32_t fx, fy;
	const uint8_t *p0, *p1;

	xq = fix375_clampq(xq, w - 1);
	yq = fix375_clampq(yq, h - 1);
	ix = (int)(xq >> 32);
	iy = (int)(yq >> 32);
	fx = (uint32_t)((xq >> 16) & 0xffff);
	fy = (uint32_t)((yq >> 16) & 0xffff);
	p0 = plane + (size_t)iy * rb + (size_t)ix * 2;
	p1 = p0 + rb;
	u0 = p0[0] + (((int)p0[2] - (int)p0[0]) * (int)fx >> 16);
	u1 = p1[0] + (((int)p1[2] - (int)p1[0]) * (int)fx >> 16);
	v0 = p0[1] + (((int)p0[3] - (int)p0[1]) * (int)fx >> 16);
	v1 = p1[1] + (((int)p1[3] - (int)p1[1]) * (int)fx >> 16);
	*outu = u0 + (((u1 - u0) * (int)fy) >> 16);
	*outv = v0 + (((v1 - v0) * (int)fy) >> 16);
}

struct fix375_yjob {
	uint8_t *ybase;
	size_t rb;
	int mode;
	int y0, y1;
};

static void
fix375_y_rows(const struct fix375_yjob *job)
{
	const int64_t row_step = job->mode == 0 ? -3445136434LL : 3445136434LL;
	const int64_t by0 = (int64_t)((job->mode == 0 ? 1202.7 : 300.3) * (double)FIX375_Q32);
	int y, xo;

	for (y = job->y0; y < job->y1; y++) {
		uint8_t *out = job->ybase + (size_t)y * job->rb;
		int64_t bx = (int64_t)(((y + 0.5) * 0.4504 - 0.5) * (double)FIX375_Q32);
		int64_t yacc = by0;

		for (xo = 0; xo < FIX375_OW; xo++) {
			out[xo] = (uint8_t)fix375_bilin(fix375_band_y, FIX375_BW, FIX375_BW, FIX375_BH, bx, yacc);
			yacc += row_step;
		}
	}
}

static void *
fix375_y_worker(void *arg)
{
	fix375_y_rows((const struct fix375_yjob *)arg);
	return NULL;
}

static void
fix375_dump_fixed(CVPixelBufferRef image, int mode, const uint8_t *ybase, size_t rb)
{
	static bool done[2];
	char path[96];
	int fd;
	size_t y;

	if (!hakios_debug_enabled())
		return;
	if (done[mode]) {
		return;
	}
	done[mode] = true;
	snprintf(path, sizeof(path), "/private/var/tmp/hakios_preview_fixed_%s_y.raw", mode == 0 ? "back" : "front");
	fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0) {
		return;
	}
	for (y = 0; y < FIX375_OH; y++) {
		size_t off = 0;

		while (off < FIX375_OW) {
			ssize_t n = write(fd, ybase + y * rb + off, FIX375_OW - off);

			if (n <= 0) {
				close(fd);
				return;
			}
			off += (size_t)n;
		}
	}
	close(fd);
	say("hakios: mediaserverd: fix_375: dumpFixed %s\n", path);
	(void)image;
}

/* mode 0: back camera (rot 90, no flip): output(xo,yo) reads band row 1202.7 - xo*0.8021333.
 * mode 1: front camera (rot 270, vertical flip): reads band row 300.3 + xo*0.8021333.
 * Both read band column (yo+0.5)*1126/2500 - 0.5 for luma (UV half size).  The band rows are
 * indices into the scratch copy (band row 0 = canvas row 336).  Returns 1 if rewritten. */
static int
fix375_render_upright(CVPixelBufferRef image, int mode)
{
	struct fix375_yjob jobs[3];
	pthread_t th[3];
	bool started[3] = { false, false, false };
	size_t rb0, rb1, y;
	uint8_t *ybase, *uvbase;
	const int64_t uv_step = mode == 0 ? -3445136434LL : 3445136434LL;
	const int64_t uv_y0 = (int64_t)((mode == 0 ? 600.8994666666666 : 150.10053333333335) * (double)FIX375_Q32);
	int k, cy, cx;

	if (CVPixelBufferLockBaseAddress(image, 0) != kCVReturnSuccess) {
		say("hakios: mediaserverd: fix_375: cannot lock the stitcher frame for writing\n");
		return 0;
	}
	rb0 = CVPixelBufferGetBytesPerRowOfPlane(image, 0);
	rb1 = CVPixelBufferGetBytesPerRowOfPlane(image, 1);
	ybase = CVPixelBufferGetBaseAddressOfPlane(image, 0);
	uvbase = CVPixelBufferGetBaseAddressOfPlane(image, 1);
	if (ybase == NULL || uvbase == NULL || rb0 < FIX375_BW || rb1 < FIX375_UW * 2) {
		CVPixelBufferUnlockBaseAddress(image, 0);
		return 0;
	}
	if (fix375_band_y == NULL) {
		fix375_band_y = (uint8_t *)malloc((size_t)FIX375_BW * FIX375_BH);
		fix375_band_uv = (uint8_t *)malloc((size_t)FIX375_UW * 2 * FIX375_BUVH);
	}
	if (fix375_band_y == NULL || fix375_band_uv == NULL) {
		CVPixelBufferUnlockBaseAddress(image, 0);
		return 0;
	}
	for (y = 0; y < FIX375_BH; y++) {
		memcpy(fix375_band_y + y * FIX375_BW, ybase + (FIX375_BY0 + y) * rb0, FIX375_BW);
	}
	for (y = 0; y < FIX375_BUVH; y++) {
		memcpy(fix375_band_uv + y * FIX375_UW * 2, uvbase + (FIX375_BUVY0 + y) * rb1, FIX375_UW * 2);
	}

	/* Luma in three pthreads (the main thread does UV meanwhile). */
	for (k = 0; k < 3; k++) {
		jobs[k].ybase = ybase;
		jobs[k].rb = rb0;
		jobs[k].mode = mode;
		jobs[k].y0 = k * FIX375_OH / 3;
		jobs[k].y1 = (k + 1) * FIX375_OH / 3;
		if (pthread_create(&th[k], NULL, fix375_y_worker, &jobs[k]) == 0) {
			started[k] = true;
		} else {
			fix375_y_rows(&jobs[k]);
		}
	}

	/* Interleaved UV, half size. */
	for (cy = 0; cy < FIX375_UH; cy++) {
		uint8_t *out = uvbase + (size_t)cy * rb1;
		int64_t bx = (int64_t)(((2 * cy + 1) * 0.2252 - 0.5) * (double)FIX375_Q32);
		int64_t yacc = uv_y0;

		for (cx = 0; cx < FIX375_UW; cx++) {
			int u, v;

			fix375_bilin_uv(fix375_band_uv, FIX375_UW * 2, FIX375_UW, FIX375_BUVH, bx, yacc, &u, &v);
			out[cx * 2] = (uint8_t)u;
			out[cx * 2 + 1] = (uint8_t)v;
			yacc += uv_step;
		}
	}
	for (k = 0; k < 3; k++) {
		if (started[k]) {
			pthread_join(th[k], NULL);
		}
	}
	fix375_dump_fixed(image, mode, ybase, rb0);
	CVPixelBufferUnlockBaseAddress(image, 0);
	return 1;
}

static void
fix375_stitcher_fixup(id output, CMSampleBufferRef sample_buffer)
{
	static struct { int rot, fh, fv; unsigned n; } seen[8];
	static unsigned nseen, nfixed[2];
	static uint64_t t_first[2];
	CVImageBufferRef image = CMSampleBufferGetImageBuffer(sample_buffer);
	id node;
	const char *cname;
	size_t w, h, planes, i;
	uint32_t pf;
	unsigned char *p;
	int rot, fh, fv, mode = -1;
	double *tr;

	if (image == NULL) {
		return;
	}
	node = ((id (*)(id, SEL))objc_msgSend)(output, sel_registerName("node"));
	if (node == NULL) {
		return;
	}
	cname = object_getClassName(node);
	if (cname == NULL || strcmp(cname, "BWPreviewStitcherNode") != 0) {
		return;
	}
	w = CVPixelBufferGetWidth(image);
	h = CVPixelBufferGetHeight(image);
	planes = CVPixelBufferGetPlaneCount(image);
	pf = CVPixelBufferGetPixelFormatType(image);
	if (w != FIX375_OW || h != FIX375_OH || planes < 2 || (pf != 0x34323066u && pf != 0x34323076u)) {
		return;
	}
	p = (unsigned char *)node;
	rot = *(int *)(p + 0x88);
	fh = p[0x8c];
	fv = p[0x8d];
	tr = (double *)(p + 0x1a0);
	for (i = 0; i < nseen; i++) {
		if (seen[i].rot == rot && seen[i].fh == fh && seen[i].fv == fv) {
			break;
		}
	}
	if (i == nseen && nseen < sizeof(seen) / sizeof(seen[0])) {
		seen[nseen].rot = rot;
		seen[nseen].fh = fh;
		seen[nseen].fv = fv;
		seen[nseen].n = 0;
		nseen++;
		say("hakios: mediaserverd: fix_375: stitcher@%p rot=%d flip=%d/%d outDim=%dx%d transform=[%.4f %.4f %.4f %.4f %.3f %.3f] aspect=%.4f blackFill=%d rotS=%p/%p\n",
		    node, rot, fh, fv, *(int *)(p + 0x80), *(int *)(p + 0x84),
		    tr[0], tr[1], tr[2], tr[3], tr[4], tr[5],
		    *(float *)(p + 0x370), p[0x508], *(void **)(p + 0x188), *(void **)(p + 0x190));
		fix375_dump_raw(image, rot, fh, fv);
	}
	if (i < nseen && seen[i].n < 2) {
		seen[i].n++;
	}
	if (rot == 90 && fh == 0 && fv == 0) {
		mode = 0;
	} else if (rot == 270 && fh == 0 && fv == 1) {
		mode = 1;
	}
	if (mode >= 0) {
		uint64_t now = mach_absolute_time();

		if (fix375_render_upright(image, mode)) {
			nfixed[mode]++;
			if (nfixed[mode] == 1) {
				char stats[144];

				fix373_sb_map(image, stats, sizeof(stats));
				say("hakios: mediaserverd: fix_375: first upright %s frame out, map=%s\n",
				    mode == 0 ? "back" : "front", stats);
				t_first[mode] = now;
			}
			if (nfixed[mode] % 30 == 0) {
				mach_timebase_info_data_t tb;

				mach_timebase_info(&tb);
				if (t_first[mode] != 0) {
					double ms = (double)(now - t_first[mode]) * (double)tb.numer / (double)tb.denom / 1e6;

					say("hakios: mediaserverd: fix_375: %s %u frames upright, avg %.1f ms/frame (%.1f fps)\n",
					    mode == 0 ? "back" : "front", nfixed[mode], ms / (double)nfixed[mode],
					    ms > 0 ? 1000.0 * (double)nfixed[mode] / ms : 0.0);
				}
			}
		}
	}
}

static IMP original_emit_sample_buffer;

static void
emit_sample_buffer(id self, SEL selector, CMSampleBufferRef sample_buffer)
{
	static bool said;

	if (sample_buffer == NULL) {
		if (!said) {
			said = true;
			say("hakios: mediaserverd: a node's output was given no sample buffer (the silent audio source's): not passed on\n");
		}
		return;
	}
	if (hakios_debug_enabled())
		fix374_emit_probe(self, sample_buffer);
	fix375_stitcher_fixup(self, sample_buffer);
	{
		static unsigned big_said;
		CVImageBufferRef image = CMSampleBufferGetImageBuffer(sample_buffer);

		if (image != NULL && CVPixelBufferGetWidth(image) >= 2000 && big_said < 80) {
			id node = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("node"));
			id conn = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("connection"));
			id inp = conn != NULL ? ((id (*)(id, SEL))objc_msgSend)(conn, sel_registerName("input")) : nil;
			id dst = inp != NULL ? ((id (*)(id, SEL))objc_msgSend)(inp, sel_registerName("node")) : nil;
			char stats[144];

			big_said++;
			say("hakios: mediaserverd: fix_359: big picture out of %s (%zux%zu) out=%p dst=%s #%u\n",
			    node != NULL ? object_getClassName(node) : "(nil)", CVPixelBufferGetWidth(image),
			    CVPixelBufferGetHeight(image), self, dst != NULL ? object_getClassName(dst) : "(none)", big_said);
			fix373_sb_map(image, stats, sizeof stats);
			say("hakios: mediaserverd: fix_373: %s out %s\n", node != NULL ? object_getClassName(node) : "(nil)", stats);
		}
	}
	time_photo_encoder(self, sample_buffer);
	((void (*)(id, SEL, CMSampleBufferRef))original_emit_sample_buffer)(self, selector, sample_buffer);
}

/*
 * The photograph's encoder. Camera.app asks for HEIC -- HEVC inside a HEIF file, which CMPhoto makes
 * through VideoToolbox -- and VideoToolbox here has no HEVC encoder but the iPhone's hardware ones
 * (com.apple.videotoolbox.videoencoder.hevc and .hevc.gva, behind its AVE): the photo encoder node
 * failed with kVTCouldNotFindVideoEncoderErr (-12908). Apple's software HEVC codec is in the system
 * all the same, VCPHEVC.videocodec, whose decoder VideoToolbox takes here for every HEIC picture (see
 * the top), and there is an encoder in it, HEVCVideoEncoder_CreateInstance, that iOS never registers:
 * the codec's VCPHEVCRegisterEncoder is an empty function. It is registered here, as the codec
 * registers its decoder (VTRegisterVideoDecoderWithInfo, not hardware accelerated).
 */
static void
register_hevc_encoder(void)
{
	void *codec = dlopen("/System/Library/VideoCodecs/VCPHEVC.videocodec", RTLD_NOW | RTLD_LOCAL);
	void *vt = dlopen("/System/Library/Frameworks/VideoToolbox.framework/VideoToolbox", RTLD_NOW | RTLD_GLOBAL);
	void *create = codec != NULL ? dlsym(codec, "HEVCVideoEncoder_CreateInstance") : NULL;
	int (*register_encoder)(uint32_t, CFDictionaryRef, void *) = vt != NULL ? dlsym(vt, "VTRegisterVideoEncoderWithInfo") : NULL;
	CFStringRef *id_key = vt != NULL ? dlsym(vt, "kVTVideoEncoderList_EncoderID") : NULL;
	CFStringRef *name_key = vt != NULL ? dlsym(vt, "kVTVideoEncoderList_EncoderName") : NULL;
	CFStringRef *hardware_key = vt != NULL ? dlsym(vt, "kVTVideoEncoderList_IsHardwareAccelerated") : NULL;
	int status;

	if (create == NULL || register_encoder == NULL || id_key == NULL || name_key == NULL || hardware_key == NULL) {
		say("hakios: mediaserverd: no software HEVC encoder to register (%s)\n", codec == NULL ? "no VCPHEVC.videocodec" :
		    create == NULL ? "no HEVCVideoEncoder_CreateInstance" : "VideoToolbox without VTRegisterVideoEncoderWithInfo");
		return;
	}
	const void *keys[] = { *id_key, *name_key, *hardware_key };
	const void *values[] = { CFSTR("com.apple.videotoolbox.videoencoder.hevc.vcp"), CFSTR("HEVC (VCPHEVC, software)"),
		kCFBooleanFalse };
	CFDictionaryRef info = CFDictionaryCreate(NULL, keys, values, 3, &kCFTypeDictionaryKeyCallBacks,
	    &kCFTypeDictionaryValueCallBacks);

	status = register_encoder('hvc1', info, create);
	CFRelease(info);
	say("hakios: mediaserverd: the software HEVC encoder of VCPHEVC.videocodec registered for 'hvc1' (%d)\n", status);
}

struct method_spec {
	const char *selector, *types;
	IMP imp;
};

static Class
make_class(const char *name, const struct method_spec *methods, size_t count)
{
	Class cls = objc_allocateClassPair(objc_getClass("NSObject"), name, 0);

	for (size_t i = 0; i < count; i++) {
		class_addMethod(cls, sel_registerName(methods[i].selector), methods[i].imp, methods[i].types);
	}
	objc_registerClassPair(cls);
	return cls;
}

static void
flashlight_classes(void)
{
	static const struct method_spec vendor[] = {
		{ "registerClientWithPID:clientDescription:clientPriority:canStealFromClientsWithSamePriority:"
		  "deviceSharingWithOtherClientsAllowed:deviceAvailabilityChangedHandler:", "i@:i@iBB@", (IMP)flashlight_register },
		{ "copyDeviceForClient:informClientWhenDeviceAvailableAgain:error:", "@@:iB^i", (IMP)flashlight_copy_device },
		{ "copyStreamForFlashlightWithPosition:deviceType:forDevice:", "@@:ii@", (IMP)flashlight_copy_stream },
		{ "takeBackDevice:forClient:informClientWhenDeviceAvailableAgain:", "v@:@iB", (IMP)flashlight_take_back },
		{ "activeDeviceEquals:", "B@:@", (IMP)flashlight_active_equals },
	}, stream[] = {
		{ "supportedProperties", "@@:", (IMP)flashlight_stream_properties },
		{ "setProperty:value:", "i@:@@", (IMP)flashlight_stream_set },
	};

	vendor_class = make_class("HakiosFlashlightVendor", vendor, sizeof(vendor) / sizeof(vendor[0]));
	device_class = make_class("HakiosFlashlightDevice", NULL, 0);
	stream_class = make_class("HakiosFlashlightStream", stream, sizeof(stream) / sizeof(stream[0]));
}

/*
 * iOS 26 keeps probing VideoToolbox's display-pipe alignment by querying
 * "DisplayPipePlaneBaseAlignment" on the AppleCLCD/AppleRGBOUT service and then treating the
 * returned NSNumber as a dictionary (-[__NSCFNumber objectForKey:]).  Our display has no such
 * dictionary, so answer nil to that selector on NSNumber instead of taking the exception.
 */
static id
number_object_for_key(id self, SEL selector, id key)
{
	static bool said;

	(void)self;
	(void)selector;
	if (!said) {
		char name[80] = "?";
		said = true;
		if (key != NULL && CFGetTypeID((CFTypeRef)key) == CFStringGetTypeID()) {
			CFStringGetCString((CFStringRef)key, name, sizeof(name), kCFStringEncodingUTF8);
		}
		say("hakios: mediaserverd: __NSCFNumber objectForKey:%s -> nil (VideoToolbox display-pipe probe)\n", name);
	}
	return nil;
}

static void
install_number_object_for_key(void)
{
	static bool done;
	Class cls;
	Method method;

	if (done) {
		return;
	}
	cls = objc_getClass("__NSCFNumber");
	if (cls == NULL) {
		cls = objc_getClass("NSNumber");
	}
	if (cls == NULL) {
		return;
	}
	done = true;
	method = class_getInstanceMethod(cls, sel_registerName("objectForKey:"));
	if (method == NULL) {
		class_addMethod(cls, sel_registerName("objectForKey:"), (IMP)number_object_for_key, "@@:@");
        say("hakios: mediaserverd: added -[%s objectForKey:] -> nil\n", object_getClassName((id)cls));
	}
}

/*
 * At graph build time CMCapture asks this node how many bytes each output buffer needs, and the
 * bandwidth decision walks an array of pixel formats that came back from the stream metadata
 * with an entry FigCapturePixelFormatBytesPerPixel rejects, killing cameracaptured with
 * NSInvalidArgumentException.  We log the output configuration and return a conservative fixed
 * estimate so the graph can continue; the format list itself is fixed in camera_device.c later.
 */
static uint32_t
bytes_per_output_buffer(id self, SEL selector, id output_configuration, id output_id)
{
	static unsigned said;
	char id_name[64] = "?";
	const char *description = "";
	char line[400];

	(void)self;
	(void)selector;
	if (output_id != NULL && CFGetTypeID((CFTypeRef)output_id) == CFStringGetTypeID()) {
		CFStringGetCString((CFStringRef)output_id, id_name, sizeof(id_name), kCFStringEncodingUTF8);
	}
	if (output_configuration != NULL && CFGetTypeID((CFTypeRef)output_configuration) == CFDictionaryGetTypeID()) {
		CFStringRef d = CFCopyDescription((CFTypeRef)output_configuration);
		if (d != NULL) {
			CFStringGetCString(d, line, sizeof(line), kCFStringEncodingUTF8);
			CFRelease(d);
			description = line;
		}
	}
	if (said < 16) {
		said++;
		say("hakios: mediaserverd: bytesPerOutputBuffer id=%s class=%s config=%s\n", id_name,
		    output_configuration != NULL ? object_getClassName(output_configuration) : "nil", description);
	}
	return 1920u * 1080u * 4u;
}

/*
 * iOS 26's preview sink pipeline only creates the thumbnail fan-out output when the preview
 * connection has depth-filter rendering enabled. Our camera's preview connection leaves it off,
 * while captureSession still builds a FigCaptureVideoThumbnailSinkPipeline from a nil
 * videoThumbnailSinkOutput and BWGraph throws "Output can't be nil". Treat a nil endpoint as an
 * optional edge: skip the connection instead of aborting cameracaptured.
 *
 * The movie-file scaler node is also built while the graph is still inside the configuration
 * block, but BWGraph's state flags say otherwise ("Can't connect nodes outside of a begin/commit
 * block" / "Can't currently add connections while running").  Both checks share the bypass
 * pointer at +0x88: a non-null value skips them.  Set it just for the call and put it back.
 */
static IMP original_bwgraph_connect;

static BOOL
bwgraph_connect(id self, SEL _cmd, id output, id input, unsigned int pipelineStage, BOOL deferredAttach)
{
	uint8_t *graph = (uint8_t *)self;
	uintptr_t saved_bypass = 0;
	bool forced = false;
	BOOL result;

		{
		static unsigned said_conn;
		if (said_conn < 160) {
			id in_node = input != NULL ? *(id *)((char *)input + 0x38) : nil;
			said_conn++;
			say("hakios: mediaserverd: probe connect out=%p(%s) in=%p(%s node=%p:%s) stage=%u deferred=%d caller=%#lx\n",
			    output, output != NULL ? object_getClassName(output) : "nil",
			    input, input != NULL ? object_getClassName(input) : "nil",
			    in_node, in_node != NULL ? object_getClassName(in_node) : "nil",
			    pipelineStage, deferredAttach,
			    (unsigned long)((uintptr_t)__builtin_return_address(0) - slide));
		}
	}
	if (output == NULL || input == NULL) {
		static unsigned said_nil;
		if (said_nil < 12) {
			id in_node = input != NULL ? *(id *)((char *)input + 0x38) : nil;
			said_nil++;
			say("hakios: mediaserverd: BWGraph connect skipped (output=%p input=%p inNode=%p:%s stage=%u deferred=%d caller=%#lx)\n",
			    output, input, in_node, in_node != NULL ? object_getClassName(in_node) : "nil",
			    pipelineStage, deferredAttach,
			    (unsigned long)((uintptr_t)__builtin_return_address(0) - slide));
		}
		return YES;
	}
	if (graph != NULL) {
		static unsigned said_force;
		saved_bypass = *(uintptr_t *)(graph + 0x88);
		if (saved_bypass == 0 && (graph[0x80] == 1 || (graph[0x81] & 1) == 0)) {
			if (said_force < 12) {
				said_force++;
				say("hakios: mediaserverd: BWGraph connect bypass state (running=%u block=%u) output=%p input=%p stage=%u\n",
				    graph[0x80], graph[0x81], output, input, pipelineStage);
			}
			*(uintptr_t *)(graph + 0x88) = 1;
			forced = true;
		}
	}
	result = ((BOOL (*)(id, SEL, id, id, unsigned int, BOOL))original_bwgraph_connect)(self, _cmd, output, input,
	    pipelineStage, deferredAttach);
	if (forced) {
		*(uintptr_t *)(graph + 0x88) = saved_bypass;
	}
	return result;
}

/* ---- shim-299 graph-build probes (read-only logging about the nil video source output) ---- */

static IMP original_video_capture_enabled;
static IMP original_preview_output_enabled;
static IMP original_source_video_output;
static IMP original_source_preview_output;
static IMP original_head_video_output;
static IMP original_middle_video_output;

static BOOL
probe_video_capture_enabled(id self, SEL selector)
{
	BOOL value = ((BOOL (*)(id, SEL))original_video_capture_enabled)(self, selector);
	static unsigned said;

	if (said < 24) {
		said++;
		say("hakios: mediaserverd: probe config videoCaptureOutputEnabled=%d\n", value);
	}
	return value;
}

static BOOL
probe_preview_output_enabled(id self, SEL selector)
{
	BOOL value = ((BOOL (*)(id, SEL))original_preview_output_enabled)(self, selector);
	static unsigned said;

	if (said < 24) {
		said++;
		say("hakios: mediaserverd: probe config previewOutputEnabled=%d\n", value);
	}
	return value;
}

static id
probe_source_video_output(id self, SEL selector)
{
	id value = ((id (*)(id, SEL))original_source_video_output)(self, selector);
	static unsigned said;

	if (said < 24) {
		said++;
		say("hakios: mediaserverd: probe sourceNode videoCaptureOutput=%p\n", value);
	}
	return value;
}

static id
probe_source_preview_output(id self, SEL selector)
{
	id value = ((id (*)(id, SEL))original_source_preview_output)(self, selector);
	static unsigned said;

	if (said < 24) {
		said++;
		say("hakios: mediaserverd: probe sourceNode previewOutput=%p\n", value);
	}
	return value;
}

static id
probe_head_video_output(id self, SEL selector)
{
	id value = ((id (*)(id, SEL))original_head_video_output)(self, selector);
	static unsigned said;

	if (said < 24) {
		said++;
		say("hakios: mediaserverd: probe headPipeline videoOutput=%p\n", value);
	}
	return value;
}

static id
probe_middle_video_output(id self, SEL selector, unsigned long index)
{
	id value = ((id (*)(id, SEL, unsigned long))original_middle_video_output)(self, selector, index);
	static unsigned said;

	if (said < 24) {
		said++;
		say("hakios: mediaserverd: probe middlePipeline videoOutputForTailIndex:%lu=%p\n", index, value);
	}
	return value;
}

static void
short_description(id obj, char *out, size_t size)
{
    if (obj == NULL) {
        snprintf(out, size, "nil");
    } else if (CFGetTypeID((CFTypeRef)obj) == CFNumberGetTypeID()) {
        long long value = 0;
        CFNumberGetValue((CFNumberRef)obj, kCFNumberLongLongType, &value);
        snprintf(out, size, "num(%lld)", value);
    } else if (CFGetTypeID((CFTypeRef)obj) == CFStringGetTypeID()) {
        char text[60] = "?";
        if (!CFStringGetCString((CFStringRef)obj, text, sizeof(text), kCFStringEncodingUTF8)) {
            snprintf(text, sizeof(text), "len%ld", (long)CFStringGetLength((CFStringRef)obj));
        }
        snprintf(out, size, "str(%s)", text);
    } else if (CFGetTypeID((CFTypeRef)obj) == CFArrayGetTypeID()) {
        snprintf(out, size, "arr(%ld)@%p", (long)CFArrayGetCount((CFArrayRef)obj), obj);
    } else {
        snprintf(out, size, "%s@%p", object_getClassName(obj), obj);
    }
}

static IMP original_conn_id;
static IMP original_conn_device_type;

static id
probe_conn_id(id self, SEL selector)
{
    id value = ((id (*)(id, SEL))original_conn_id)(self, selector);
    static unsigned said;
    if (said < 40) {
        char desc[96];
        said++;
        short_description(value, desc, sizeof(desc));
        say("hakios: mediaserverd: probe connectionID self=%p -> %s caller=%#lx\n", self, desc,
            (unsigned long)((uintptr_t)__builtin_return_address(0) - slide));
    }
    return value;
}

static int
probe_conn_device_type(id self, SEL selector)
{
    int value = ((int (*)(id, SEL))original_conn_device_type)(self, selector);
    static unsigned said;
    if (said < 40) {
        said++;
        say("hakios: mediaserverd: probe underlyingDeviceType self=%p -> %d caller=%#lx\n", self, value,
            (unsigned long)((uintptr_t)__builtin_return_address(0) - slide));
    }
    return value;
}

static void
dump_output_ref(const char *tag, id output)
{
    id consumer;
    char desc[64];

    if (output == NULL) {
        say("hakios: mediaserverd: probe   %s = (null)\n", tag);
        return;
    }
    consumer = *(id *)((char *)output + 0x10);
    desc[0] = '\0';
    short_description(*(id *)((char *)output + 0x8), desc, sizeof(desc));
    say("hakios: mediaserverd: probe   %s = %p name=%s consumer=%p(%s)\n", tag, output, desc, consumer,
        consumer != NULL ? object_getClassName(consumer) : "none");
}

static void
dump_node_outputs(id node, const char *tag)
{
    id outputs;

    if (node == NULL) {
        say("hakios: mediaserverd: probe   %s = (null)\n", tag);
        return;
    }
    say("hakios: mediaserverd: probe   %s = %p class=%s\n", tag, node, object_getClassName(node));
    outputs = *(id *)((char *)node + 0x20);
    if (outputs != NULL && CFGetTypeID((CFTypeRef)outputs) == CFArrayGetTypeID()) {
        CFIndex n = CFArrayGetCount((CFArrayRef)outputs), j;
        say("hakios: mediaserverd: probe     outputs count=%ld\n", (long)n);
        for (j = 0; j < n && j < 8; j++) {
            char t2[48];
            snprintf(t2, sizeof(t2), "%s.out[%ld]", tag, (long)j);
            dump_output_ref(t2, (id)CFArrayGetValueAtIndex((CFArrayRef)outputs, j));
        }
    } else {
        say("hakios: mediaserverd: probe     outputs=%p class=%s\n", outputs,
            outputs != NULL ? object_getClassName(outputs) : "nil");
    }
}

static void
dump_preview_state(id p)
{
    int device_type;

    device_type = p != NULL ? *(int *)((char *)p + 0xf8) : -1;
    say("hakios: mediaserverd: probe previewSinkPipeline self=%p class=%s dev=%d\n", p,
        p != NULL ? object_getClassName(p) : "(null)", device_type);
    if (p == NULL) {
        return;
    }
    dump_output_ref("sink._upstreamOutput", *(id *)((char *)p + 0x28));
    dump_output_ref("ivar _sceneClassifierPipelineUpstreamOutput", *(id *)((char *)p + 0x60));
    dump_output_ref("ivar _sensitiveContentAnalyzerSinkOutput", *(id *)((char *)p + 0xa8));
    dump_output_ref("ivar _metadataSinkOutput", *(id *)((char *)p + 0xb0));
    dump_output_ref("ivar _videoThumbnailSinkOutput", *(id *)((char *)p + 0xb8));
    dump_output_ref("ivar _depthDataSinkOutput", *(id *)((char *)p + 0xc0));
    dump_node_outputs(*(id *)((char *)p + 0x30), "scalerNode");
    dump_node_outputs(*(id *)((char *)p + 0x38), "imageQueueSinkNode");
    dump_node_outputs(*(id *)((char *)p + 0x40), "sceneClassifierSinkNode");
    dump_node_outputs(*(id *)((char *)p + 0x48), "filterNode");
    dump_node_outputs(*(id *)((char *)p + 0x50), "timeMachineSinkNode");
    dump_node_outputs(*(id *)((char *)p + 0x58), "zoomPIPOverlayNode");
    dump_node_outputs(*(id *)((char *)p + 0x80), "previewStabilizationNode");
    dump_node_outputs(*(id *)((char *)p + 0x98), "previewStitcher");
    dump_node_outputs(*(id *)((char *)p + 0xa0), "lowLatencyStabilizationNode");
}

static IMP original_preview_metadata_sink_output;

static id
hook_preview_metadata_sink_output(id self, SEL selector)
{
    static unsigned said;
    id value;
    unsigned idx = 0;
    if (self == NULL) return nil;

    if (said < 8) {
        idx = ++said;
        say("hakios: mediaserverd: probe hooked metadataSinkOutput#%u self=%p\n", idx, self);
        if (idx <= 2) {
            dump_preview_state(self);
        }
    }
    value = original_preview_metadata_sink_output != NULL ?
        ((id (*)(id, SEL))original_preview_metadata_sink_output)(self, selector) : nil;
    if (idx != 0) {
        say("hakios: mediaserverd: probe metadataSinkOutput#%u original returned %p\n", idx, value);
    }
    return value;
}

static void
install_preview_metadata_hook(void)
{
    static bool done;
    Class cls;
    Method method;

    if (done) {
        return;
    }
    cls = objc_getClass("FigCapturePreviewSinkPipeline");
    if (cls == NULL) {
        return;
    }
    method = class_getInstanceMethod(cls, sel_registerName("metadataSinkOutput"));
    if (method == NULL) {
        return;
    }
    original_preview_metadata_sink_output = method_getImplementation(method);
    method_setImplementation(method, (IMP)hook_preview_metadata_sink_output);
    done = true;
    say("hakios: mediaserverd: probe hooked metadataSinkOutput orig=%#lx\n",
        (unsigned long)((uintptr_t)original_preview_metadata_sink_output - slide));
}

static const char *
preview_probe_desc(id obj, char *buf, size_t len)
{
    CFTypeID type;
    int value;

    if (obj == NULL) {
        return "nil";
    }
    type = CFGetTypeID((CFTypeRef)obj);
    if (type == CFStringGetTypeID()) {
        if (CFStringGetCString((CFStringRef)obj, buf, (CFIndex)len, kCFStringEncodingUTF8)) {
            return buf;
        }
        return "str?";
    }
    if (type == CFNumberGetTypeID()) {
        value = 0;
        CFNumberGetValue((CFNumberRef)obj, kCFNumberIntType, &value);
        snprintf(buf, len, "N#%d", value);
        return buf;
    }
    snprintf(buf, len, "%s@%p", object_getClassName(obj), obj);
    return buf;
}

static IMP original_preview_init, original_preview_add, original_preview_lookup;
static unsigned preview_init_said, preview_add_said, preview_lookup_said;

static void
probe_metal_once(void)
{
    static bool done;
    SEL sel;
    int count, i, matched = 0;
    Class *classes;
    id (*create_device)(void);
    id dev;

    if (done) {
        return;
    }
    done = true;
    sel = sel_registerName("metalDevice");
    count = objc_getClassList(NULL, 0);
    if (count > 0) {
        classes = (Class *)malloc((size_t)count * sizeof(Class));
        if (classes != NULL) {
            count = objc_getClassList(classes, count);
            for (i = 0; i < count; i++) {
                if (class_getClassMethod(classes[i], sel) != NULL) {
                    id d = ((id (*)(id, SEL))objc_msgSend)((id)classes[i], sel);
                    say("hakios: mediaserverd: probe metalDevice cls=%s -> %p class=%s\n",
                        class_getName(classes[i]), d, d != nil ? object_getClassName(d) : "nil");
                    matched++;
                }
            }
            free(classes);
        }
    }
    create_device = (id (*)(void))dlsym(RTLD_DEFAULT, "MTLCreateSystemDefaultDevice");
    dev = create_device != NULL ? create_device() : nil;
    say("hakios: mediaserverd: probe MTLCreateSystemDefaultDevice fn=%p -> %p class=%s (matched=%d)\n",
        (void *)create_device, dev, dev != nil ? object_getClassName(dev) : "nil", matched);
}

static void
dump_preview_raw(id p)
{
    static const unsigned offs[] = { 0x28, 0x30, 0x38, 0x40, 0x48, 0x50, 0x58, 0x60, 0x80, 0xa8, 0xb0, 0xb8, 0xc0, 0xf0, 0xf8 };
    size_t i;

    if (p == NULL) {
        return;
    }
    for (i = 0; i < sizeof(offs) / sizeof(offs[0]); i++) {
        say("hakios: mediaserverd: probe   raw[%#x] = %#lx\n", offs[i], *(unsigned long *)((char *)p + offs[i]));
    }
}

static void
dump_preview_all(id p)
{
    unsigned off;

    if (p == NULL) {
        return;
    }
    for (off = 0; off < 0x160; off += 8) {
        say("hakios: mediaserverd: probe   q[%#x] = %#lx\n", off, *(unsigned long *)((char *)p + off));
    }
}

static void
dump_preview_config(id c)
{
    unsigned off;
    static const unsigned qoffs[] = { 0x8, 0x10, 0x18, 0x20, 0x28, 0x30, 0x38, 0x40, 0x48, 0xe8 };
    size_t i;

    if (c == NULL) {
        say("hakios: mediaserverd: probe config=(null)\n");
        return;
    }
    for (i = 0; i < sizeof(qoffs) / sizeof(qoffs[0]); i++) {
        off = qoffs[i];
        say("hakios: mediaserverd: probe   cfg[%#x] = %#lx\n", off, *(unsigned long *)((char *)c + off));
    }
    say("hakios: mediaserverd: probe   cfg bytes[0x80..0xbc] = %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x\n",
        ((unsigned char *)c)[0x80], ((unsigned char *)c)[0x81], ((unsigned char *)c)[0x82], ((unsigned char *)c)[0x83],
        ((unsigned char *)c)[0x84], ((unsigned char *)c)[0x85], ((unsigned char *)c)[0x86], ((unsigned char *)c)[0x87],
        ((unsigned char *)c)[0x88], ((unsigned char *)c)[0x89], ((unsigned char *)c)[0x8a], ((unsigned char *)c)[0x8b],
        ((unsigned char *)c)[0x8c], ((unsigned char *)c)[0x8d], ((unsigned char *)c)[0x8e], ((unsigned char *)c)[0x8f],
        ((unsigned char *)c)[0x90], ((unsigned char *)c)[0x91], ((unsigned char *)c)[0x92], ((unsigned char *)c)[0x93],
        ((unsigned char *)c)[0x94], ((unsigned char *)c)[0x95], ((unsigned char *)c)[0x96], ((unsigned char *)c)[0x97],
        ((unsigned char *)c)[0x98], ((unsigned char *)c)[0x99], ((unsigned char *)c)[0x9a], ((unsigned char *)c)[0x9b],
        ((unsigned char *)c)[0x9c], ((unsigned char *)c)[0x9d], ((unsigned char *)c)[0x9e], ((unsigned char *)c)[0x9f],
        ((unsigned char *)c)[0xa0], ((unsigned char *)c)[0xa1], ((unsigned char *)c)[0xa2], ((unsigned char *)c)[0xa3],
        ((unsigned char *)c)[0xa4], ((unsigned char *)c)[0xa5], ((unsigned char *)c)[0xa6], ((unsigned char *)c)[0xa7],
        ((unsigned char *)c)[0xa8], ((unsigned char *)c)[0xa9], ((unsigned char *)c)[0xaa], ((unsigned char *)c)[0xab],
        ((unsigned char *)c)[0xac], ((unsigned char *)c)[0xad], ((unsigned char *)c)[0xae], ((unsigned char *)c)[0xaf],
        ((unsigned char *)c)[0xb0], ((unsigned char *)c)[0xb1], ((unsigned char *)c)[0xb2], ((unsigned char *)c)[0xb3],
        ((unsigned char *)c)[0xb4], ((unsigned char *)c)[0xb5], ((unsigned char *)c)[0xb6], ((unsigned char *)c)[0xb7],
        ((unsigned char *)c)[0xb8], ((unsigned char *)c)[0xb9], ((unsigned char *)c)[0xba], ((unsigned char *)c)[0xbb]);
}

static id
hook_preview_init(id self, SEL selector, id config, id source_preview_output, id image_queue_sink_node, id graph, id name,
    id inference_scheduler, id capture_device, id preview_tap_delegate, id zoom_pip_overlay_delegate,
    id source_still_image_outputs_by_port_type)
{
    id result;
    char b1[64], b2[64], b3[64];

    probe_metal_once();
    if (preview_init_said < 2) {
        say("hakios: mediaserverd: probe previewInitCall self=%p orig=%p code0=%08x config=%p srcOut=%p imageQ=%p graph=%p name=%p inf=%p dev=%p tap=%p zoom=%p still=%p\n",
            self, (void *)original_preview_init,
            original_preview_init != NULL ? *(unsigned int *)original_preview_init : 0,
            config, source_preview_output, image_queue_sink_node, graph, name, inference_scheduler,
            capture_device, preview_tap_delegate, zoom_pip_overlay_delegate,
            source_still_image_outputs_by_port_type);
        say("hakios: mediaserverd: probe preInit self=%p q[0x28]=%#lx q[0xf0]=%#lx q[0xf8]=%#lx\n", self,
            self != NULL ? *(unsigned long *)((char *)self + 0x28) : 0,
            self != NULL ? *(unsigned long *)((char *)self + 0xf0) : 0,
            self != NULL ? *(unsigned long *)((char *)self + 0xf8) : 0);
    }
    result = original_preview_init != NULL ?
        ((id (*)(id, SEL, id, id, id, id, id, id, id, id, id, id))original_preview_init)(self, selector, config,
        source_preview_output, image_queue_sink_node, graph, name, inference_scheduler, capture_device,
        preview_tap_delegate, zoom_pip_overlay_delegate, source_still_image_outputs_by_port_type) : nil;
    if (preview_init_said < 8) {
        preview_init_said++;
        say("hakios: mediaserverd: probe previewInit self=%p srcPreviewOut=%s imageQ=%p name=%s -> %p class=%s\n",
            self, preview_probe_desc(source_preview_output, b1, sizeof(b1)), image_queue_sink_node,
            preview_probe_desc(name, b2, sizeof(b2)), result, result ? object_getClassName(result) : "nil");
        say("hakios: mediaserverd: probe previewInitArgs config=%p class=%s imageQ=%p graph=%p nameObj=%p inf=%p dev=%p tap=%p zoom=%p still=%p\n",
            config, config ? object_getClassName(config) : "nil", image_queue_sink_node, graph, name,
            inference_scheduler, capture_device, preview_tap_delegate, zoom_pip_overlay_delegate,
            source_still_image_outputs_by_port_type);
        if (preview_init_said <= 4) {
            dump_preview_config(config);
        }
        if (result != NULL) {
            id scaler = *(id *)((char *)result + 0x30);
            const int *tr = (const int *)((char *)result + 0xd0);

            say("hakios: mediaserverd: fix_374: previewInit#%u self=%p result=%p transform=%d,%d,%d,%d rotIvar=%d srcDev=%d scaler=%p imageQ=%p\n",
                preview_init_said, self, result, tr[0], tr[1], tr[2], tr[3],
                *(int *)((char *)result + 0x130), *(int *)((char *)result + 0xf8), scaler, image_queue_sink_node);
            if (scaler != NULL && strcmp(object_getClassName(scaler), "BWPixelTransferNode") == 0) {
                fix374_node_props("postInitScaler", scaler);
            }
            dump_preview_state(result);
            dump_preview_raw(result);
            if (preview_init_said == 1) {
                dump_preview_all(result);
            }
        }
        (void)b3;
    }
    return result;
}

static id last_added_preview;

static void
hook_preview_add(id self, SEL selector, id pipeline)
{
    char b1[256], b2[64];

    if (pipeline != NULL) {
        last_added_preview = pipeline;
    }

    if (preview_add_said < 8) {
        preview_add_said++;
        if (pipeline != NULL && strstr(object_getClassName(pipeline), "PreviewSinkPipeline") != NULL) {
            say("hakios: mediaserverd: probe addPreview self=%p pipeline=%p srcID=%s srcDev=%d\n", self, pipeline,
                preview_probe_desc(*(id *)((char *)pipeline + 0xf0), b1, sizeof(b1)),
                *(int *)((char *)pipeline + 0xf8));
        } else {
            say("hakios: mediaserverd: probe addPreview self=%p pipeline=%s\n", self,
                preview_probe_desc(pipeline, b2, sizeof(b2)));
        }
        if (preview_add_said <= 2 && pipeline != NULL &&
            strstr(object_getClassName(pipeline), "PreviewSinkPipeline") != NULL) {
            dump_preview_state(pipeline);
        }
    }
    if (original_preview_add != NULL) {
        ((void (*)(id, SEL, id))original_preview_add)(self, selector, pipeline);
    }
}

static id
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
            say("hakios: mediaserverd: probe lookupPreview FALLBACK self=%p srcID=%s srcDev=%d -> %p (bound ivars)\n",
                self, preview_probe_desc(source_id, b1, sizeof(b1)), device_type, result);
        }
    } else if (preview_lookup_said < 12) {
        preview_lookup_said++;
        say("hakios: mediaserverd: probe lookupPreview self=%p srcID=%s srcDev=%d -> %p\n", self,
            preview_probe_desc(source_id, b1, sizeof(b1)), device_type, result);
    }
    return result;
}

static void
install_preview_session_probes(void)
{
    static bool done;
    Class cls;
    Method method;

    if (done) {
        return;
    }
    cls = objc_getClass("FigCapturePreviewSinkPipeline");
    if (cls != NULL && original_preview_init == NULL) {
        method = class_getInstanceMethod(cls, sel_registerName(
            "initWithConfiguration:sourcePreviewOutput:imageQueueSinkNode:graph:name:inferenceScheduler:captureDevice:previewTapDelegate:zoomPIPOverlayDelegate:sourceStillImageOutputsByPortType:"));
        if (method != NULL) {
            original_preview_init = method_getImplementation(method);
            method_setImplementation(method, (IMP)hook_preview_init);
            say("hakios: mediaserverd: probe hooked previewInit orig=%#lx\n",
                (unsigned long)((uintptr_t)original_preview_init - slide));
        }
    }
    {
        static const char *session_classes[] = { "FigCaptureSessionPipelines", "FigCaptureSession" };
        size_t ci;

        for (ci = 0; ci < sizeof(session_classes) / sizeof(session_classes[0]); ci++) {
            cls = objc_getClass(session_classes[ci]);
            if (cls == NULL) {
                continue;
            }
            if (original_preview_add == NULL) {
                method = class_getInstanceMethod(cls, sel_registerName("addPreviewSinkPipeline:"));
                if (method != NULL) {
                    original_preview_add = method_getImplementation(method);
                    method_setImplementation(method, (IMP)hook_preview_add);
                    say("hakios: mediaserverd: probe hooked addPreview cls=%s orig=%#lx\n", session_classes[ci],
                        (unsigned long)((uintptr_t)original_preview_add - slide));
                }
            }
            if (original_preview_lookup == NULL) {
                method = class_getInstanceMethod(cls,
                    sel_registerName("previewSinkPipelineWithSourceID:sourceDeviceType:"));
                if (method != NULL) {
                    original_preview_lookup = method_getImplementation(method);
                    method_setImplementation(method, (IMP)hook_preview_lookup);
                    say("hakios: mediaserverd: probe hooked lookupPreview cls=%s orig=%#lx\n", session_classes[ci],
                        (unsigned long)((uintptr_t)original_preview_lookup - slide));
                }
            }
        }
    }
    if (original_preview_init != NULL && original_preview_add != NULL && original_preview_lookup != NULL) {
        done = true;
    }
}

static void
dump_methods_of(const char *class_name)
{
    Class cls = objc_getClass(class_name);
    Class c;

    if (cls == NULL) {
        say("hakios: mediaserverd: probe class %s missing\n", class_name);
        return;
    }
    for (c = cls; c != Nil; c = class_getSuperclass(c)) {
        unsigned count = 0, i;
        Method *methods = class_copyMethodList(c, &count);
        say("hakios: mediaserverd: probe methods of %s: %u\n", class_getName(c), count);
        for (i = 0; i < count && i < 200; i++) {
            say("hakios: mediaserverd: probe   -[%s %s] %#lx\n", class_getName(c),
                sel_getName(method_getName(methods[i])),
                (unsigned long)((uintptr_t)method_getImplementation(methods[i]) - slide));
        }
        if (methods != NULL) {
            free(methods);
        }
    }
}

static void
dump_methods_once(void)
{
    static bool done;
    static const char *names[] = {
        "FigCapturePreviewSinkPipeline", "FigCaptureSinkPipeline",
        "FigCapturePreviewSinkPipelineConfiguration", "FigCaptureMetadataSinkPipeline",
        "FigCaptureMetadataSinkPipelineConfiguration", "BWGraph", "BWFanOutNode", "BWNode",
    };
    size_t i;

    if (done) {
        return;
    }
    done = true;
    for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        dump_methods_of(names[i]);
    }
}

static IMP original_next_video_output;
static IMP original_next_video_output_shared;

static id
probe_next_video_output(id self, SEL selector, int device_type)
{
    id value = ((id (*)(id, SEL, int))original_next_video_output)(self, selector, device_type);
    static unsigned said;
    if (said < 40) {
        said++;
        say("hakios: mediaserverd: probe nextVideoOutput deviceType=%d -> %p\n", device_type, value);
    }
    return value;
}

static id
probe_next_video_output_shared(id self, SEL selector, int device_type, bool *shares)
{
    id value = ((id (*)(id, SEL, int, bool *))original_next_video_output_shared)(self, selector, device_type, shares);
    static unsigned said;
    if (said < 40) {
        said++;
        say("hakios: mediaserverd: probe nextVideoOutputShared deviceType=%d -> %p\n", device_type, value);
    }
    return value;
}

static IMP original_dict_set_object;

static void
probe_dict_set_object(id self, SEL selector, id object, id key)
{
    uintptr_t caller = (uintptr_t)__builtin_return_address(0) - slide;
    static unsigned said_movie, said_source;

    if (caller >= 0x1ae2ee9f0UL && caller <= 0x1ae2eeb90UL && said_movie < 40) {
        char k[80], v[80];
        said_movie++;
        short_description(key, k, sizeof(k));
        short_description(object, v, sizeof(v));
        say("hakios: mediaserverd: probe movie-source dict set key=%s value=%s dict=%p caller=%#lx\n", k, v,
            self, (unsigned long)caller);
    }
    if (caller >= 0x1ae51aa20UL && caller <= 0x1ae51aa80UL && said_source < 40) {
        char k[80], v[80];
        said_source++;
        short_description(key, k, sizeof(k));
        short_description(object, v, sizeof(v));
        say("hakios: mediaserverd: probe source-pipeline dict set key=%s value=%s dict=%p caller=%#lx\n", k, v,
            self, (unsigned long)caller);
    }
    ((void (*)(id, SEL, id, id))original_dict_set_object)(self, selector, object, key);
}

struct dict_lookup_hook {
    Class cls;
    IMP original;
};
static struct dict_lookup_hook dict_lookup_hooks[4];
static int dict_lookup_hook_count;

static IMP
dict_lookup_original(id self)
{
    Class cls = object_getClass(self);

    while (cls != NULL) {
        for (int i = 0; i < dict_lookup_hook_count; i++) {
            if (dict_lookup_hooks[i].cls == cls) {
                return dict_lookup_hooks[i].original;
            }
        }
        cls = class_getSuperclass(cls);
    }
    return NULL;
}

static id
pad_output_array(id value)
{
    CFIndex count;

    if (value == NULL || CFGetTypeID((CFTypeRef)value) != CFArrayGetTypeID()) {
        return value;
    }
    count = CFArrayGetCount((CFArrayRef)value);
    if (count <= 0 || count >= 32) {
        return value;
    }
    Class mutable_array_class = objc_getClass("NSMutableArray");
    id padded = ((id (*)(Class, SEL, unsigned long))objc_msgSend)(mutable_array_class,
        sel_registerName("arrayWithCapacity:"), 32UL);
    if (padded == nil) {
        return value;
    }
    for (int i = 0; i < 32; i++) {
        id output = (id)CFArrayGetValueAtIndex((CFArrayRef)value, i % count);
        ((void (*)(id, SEL, id))objc_msgSend)(padded, sel_registerName("addObject:"), output);
    }
    return padded;
}

static id
probe_dict_object_for_key(id self, SEL selector, id key)
{
    uintptr_t caller = (uintptr_t)__builtin_return_address(0) - slide;
    IMP original = dict_lookup_original(self);
    id value;

    if (original == NULL) {
        return nil;
    }
    value = ((id (*)(id, SEL, id))original)(self, selector, key);
    if (caller >= 0x1ae370990UL && caller <= 0x1ae370b30UL) {
        static unsigned said;
        if (said < 50) {
            char k[80], v[80];
            said++;
            short_description(key, k, sizeof(k));
            short_description(value, v, sizeof(v));
            say("hakios: mediaserverd: probe nextVideo lookup class=%s key=%s value=%s dict=%p caller=%#lx\n",
                object_getClassName(self), k, v, self, (unsigned long)caller);
        }
        value = pad_output_array(value);
    }
    return value;
}

static void
install_dict_set_probe(void)
{
    static bool done;
    static const char *const lookup_classes[] = { "__NSDictionaryM", "__NSDictionaryI" };
    Class cls;
    Method method;

    if (done) {
        return;
    }
    cls = objc_getClass("__NSDictionaryM");
    if (cls == NULL) {
        cls = objc_getClass("NSMutableDictionary");
    }
    if (cls == NULL) {
        return;
    }
    method = class_getInstanceMethod(cls, sel_registerName("setObject:forKeyedSubscript:"));
    if (method == NULL) {
        return;
    }
    original_dict_set_object = method_getImplementation(method);
    class_replaceMethod(cls, sel_registerName("setObject:forKeyedSubscript:"), (IMP)probe_dict_set_object,
        method_getTypeEncoding(method));
    for (size_t i = 0; i < sizeof(lookup_classes) / sizeof(lookup_classes[0]); i++) {
        Class lc = objc_getClass(lookup_classes[i]);
        Method lm;

        if (lc == NULL) {
            continue;
        }
        lm = class_getInstanceMethod(lc, sel_registerName("objectForKeyedSubscript:"));
        if (lm == NULL) {
            continue;
        }
        dict_lookup_hooks[dict_lookup_hook_count].cls = lc;
        dict_lookup_hooks[dict_lookup_hook_count].original = method_getImplementation(lm);
        dict_lookup_hook_count++;
        class_replaceMethod(lc, sel_registerName("objectForKeyedSubscript:"), (IMP)probe_dict_object_for_key,
            method_getTypeEncoding(lm));
    }
    done = true;
    say("hakios: mediaserverd: probe dict setObject installed on %s; lookup hooks=%d\n",
        object_getClassName((id)cls), dict_lookup_hook_count);
}

/* ---- shim-312: BWGraph commit/start failure probes ------------------------------------------------ */

static void
error_text(id error, char *out, size_t size)
{
    id desc;
    const char *text;
    char *p;

    if (out == NULL || size == 0) {
        return;
    }
    if (error == NULL) {
        snprintf(out, size, "nil");
        return;
    }
    desc = ((id (*)(id, SEL))objc_msgSend)(error, sel_registerName("description"));
    text = desc != NULL ? ((const char *(*)(id, SEL))objc_msgSend)(desc, sel_registerName("UTF8String")) : NULL;
    snprintf(out, size, "%s", text != NULL ? text : "(no description)");
    for (p = out; *p != '\0'; p++) {
        if (*p == '\n' || *p == '\r') {
            *p = ' ';
        }
    }
}

static IMP original_graph_add_node, original_graph_commit, original_graph_start, original_graph_stop,
    original_graph_set_error;

/* shim-317: follow every graph's client pid so CamProbe graphs are logged after Camera.app exhausts the first caps. */
struct graph_client_slot {
    void *graph;
    int pid;
};

static struct graph_client_slot graph_clients[64];
static int graph_first_pid;
static bool graph_first_pid_set;

static int
graph_client_pid(void *graph)
{
    int i;

    for (i = 0; i < 64; i++) {
        if (graph_clients[i].graph == graph) {
            return graph_clients[i].pid;
        }
    }
    return 0;
}

static void
graph_note_pid(void *graph, int pid)
{
    int i;

    for (i = 0; i < 64; i++) {
        if (graph_clients[i].graph == graph) {
            graph_clients[i].pid = pid;
            return;
        }
    }
    for (i = 0; i < 64; i++) {
        if (graph_clients[i].graph == NULL) {
            graph_clients[i].graph = graph;
            graph_clients[i].pid = pid;
            break;
        }
    }
    if (!graph_first_pid_set && pid > 0) {
        graph_first_pid = pid;
        graph_first_pid_set = true;
    }
}

static void
graph_forget(void *graph)
{
    int i;

    for (i = 0; i < 64; i++) {
        if (graph_clients[i].graph == graph) {
            graph_clients[i].graph = NULL;
            graph_clients[i].pid = 0;
            return;
        }
    }
}

static bool
graph_is_extra(void *graph)
{
    int pid = graph_client_pid(graph);

    return graph_first_pid_set && pid > 0 && pid != graph_first_pid;
}

static BOOL
probe_graph_add_node(id self, SEL selector, id node, id *error)
{
    install_bw_diag();
    BOOL ok = ((BOOL (*)(id, SEL, id, id *))original_graph_add_node)(self, selector, node, error);
    static unsigned said, failed, said_other;
    int extra = graph_is_extra(self);

    if ((!ok || (error != NULL && *error != NULL)) && failed < 40) {
        char desc[160];
        failed++;
        error_text(error != NULL ? *error : NULL, desc, sizeof(desc));
        say("hakios: mediaserverd: probe graph addNode self=%p pid=%d node=%s ok=%d err=%s caller=%#lx failed#%u\n",
            self, graph_client_pid(self), node != NULL ? object_getClassName(node) : "(null)", ok, desc,
            (unsigned long)((uintptr_t)__builtin_return_address(0) - slide), failed);
    } else if (ok && (extra ? said_other < 80 : said < 12)) {
        if (extra) {
            said_other++;
        } else {
            said++;
        }
        say("hakios: mediaserverd: probe graph addNode self=%p pid=%d node=%s ok=1 caller=%#lx ok#%u\n", self,
            graph_client_pid(self), node != NULL ? object_getClassName(node) : "(null)",
            (unsigned long)((uintptr_t)__builtin_return_address(0) - slide), extra ? said_other : said);
    }
    return ok;
}

static __attribute__((noinline, optnone)) BOOL
probe_graph_commit(id self, SEL selector, unsigned long long config_id, id *error)
{
    BOOL ok = ((BOOL (*)(id, SEL, unsigned long long, id *))original_graph_commit)(self, selector, config_id, error);
    static unsigned said, failed, said_other;
    uintptr_t caller_fp = (uintptr_t)__builtin_frame_address(1);
    int build_status = -999999;
    int extra = graph_is_extra(self);
    unsigned limit = extra ? 120 : 12;

    /* buildGraph keeps its running status at [sp,#0x186c]; x29 = sp + 0x70. */
    if (caller_fp != 0) {
        build_status = *(int *)(caller_fp + 0x17fc);
    }

    if (!ok || (error != NULL && *error != NULL) || (extra ? said_other < limit : said < limit)) {
        char desc[220];
        if (!ok || (error != NULL && *error != NULL)) {
            failed++;
        } else if (extra) {
            said_other++;
        } else {
            said++;
        }
        if (failed < 40 || (extra ? said_other < limit : said < limit)) {
            error_text(error != NULL ? *error : NULL, desc, sizeof(desc));
            say("hakios: mediaserverd: probe graph commit self=%p pid=%d id=%llu ok=%d err=%s status=%d bgStatus=%d fp=%p caller=%#lx n=%u/%u\n",
                self, graph_client_pid(self), config_id, ok, desc, *(int *)((char *)self + 0xe0), build_status,
                (void *)caller_fp, (unsigned long)((uintptr_t)__builtin_return_address(0) - slide),
                extra ? said_other : said, failed);
        }
    }
    return ok;
}

static BOOL
probe_graph_start(id self, SEL selector, id *error)
{
    BOOL ok = ((BOOL (*)(id, SEL, id *))original_graph_start)(self, selector, error);
    static unsigned said, failed, said_other;
    int extra = graph_is_extra(self);

    if (!ok || (error != NULL && *error != NULL)) {
        if (failed < 40 || (extra && said_other < 60)) {
            char desc[220];
            failed++;
            error_text(error != NULL ? *error : NULL, desc, sizeof(desc));
            say("hakios: mediaserverd: probe graph start self=%p pid=%d ok=%d err=%s status=%d caller=%#lx failed#%u\n",
                self, graph_client_pid(self), ok, desc, *(int *)((char *)self + 0xe0),
                (unsigned long)((uintptr_t)__builtin_return_address(0) - slide), failed);
        }
    } else if (extra ? said_other < 60 : said < 12) {
        if (extra) {
            said_other++;
        } else {
            said++;
        }
        say("hakios: mediaserverd: probe graph start self=%p pid=%d ok=1 status=%d caller=%#lx ok#%u\n", self,
            graph_client_pid(self), *(int *)((char *)self + 0xe0),
            (unsigned long)((uintptr_t)__builtin_return_address(0) - slide), extra ? said_other : said);
    }
    return ok;
}

static void
probe_graph_stop(id self, SEL selector)
{
    static unsigned said, said_other;
    int extra = graph_is_extra(self);

    if (extra ? said_other < 40 : said < 12) {
        if (extra) {
            said_other++;
        } else {
            said++;
        }
        say("hakios: mediaserverd: probe graph stop self=%p pid=%d status=%d caller=%#lx\n", self,
            graph_client_pid(self), *(int *)((char *)self + 0xe0),
            (unsigned long)((uintptr_t)__builtin_return_address(0) - slide));
    }
    ((void (*)(id, SEL))original_graph_stop)(self, selector);
}

static void
probe_graph_set_error(id self, SEL selector, int status)
{
    static unsigned said, said_other;
    int extra = graph_is_extra(self);

    ((void (*)(id, SEL, int))original_graph_set_error)(self, selector, status);
    if (status != 0 && (extra ? said_other < 60 : said < 60)) {
        if (extra) {
            said_other++;
        } else {
            said++;
        }
        say("hakios: mediaserverd: probe graph setErrorStatus self=%p pid=%d status=%d caller=%#lx #%u\n", self,
            graph_client_pid(self), status, (unsigned long)((uintptr_t)__builtin_return_address(0) - slide),
            extra ? said_other : said);
    }
}

static IMP original_graph_resolve, original_graph_wait, original_graph_startdef, original_graph_begin,
    original_graph_set_pid, original_graph_set_appid, original_graph_dealloc;

static BOOL
probe_graph_resolve(id self, SEL selector, id *error)
{
    static unsigned said, failed, said_other;
    BOOL ok = ((BOOL (*)(id, SEL, id *))original_graph_resolve)(self, selector, error);
    int extra = graph_is_extra(self);
    char desc[220];

    if ((!ok || (error != NULL && *error != NULL)) && failed < 30) {
        failed++;
        error_text(error != NULL ? *error : NULL, desc, sizeof(desc));
        say("hakios: mediaserverd: probe graph resolveFormats self=%p pid=%d ok=%d err=%s status=%d caller=%#lx failed#%u\n",
            self, graph_client_pid(self), ok, desc, *(int *)((char *)self + 0xe0),
            (unsigned long)((uintptr_t)__builtin_return_address(0) - slide), failed);
    } else if (extra ? said_other < 80 : said < 16) {
        if (extra) {
            said_other++;
        } else {
            said++;
        }
        say("hakios: mediaserverd: probe graph resolveFormats self=%p pid=%d ok=1 caller=%#lx ok#%u\n", self,
            graph_client_pid(self), (unsigned long)((uintptr_t)__builtin_return_address(0) - slide),
            extra ? said_other : said);
    }
    return ok;
}

static int
probe_graph_wait(id self, SEL selector)
{
    static unsigned said, said_other;
    int extra = graph_is_extra(self);
    int r = ((int (*)(id, SEL))original_graph_wait)(self, selector);

    if (extra ? said_other < 40 : said < 16) {
        if (extra) {
            said_other++;
        } else {
            said++;
        }
        say("hakios: mediaserverd: probe graph wait self=%p pid=%d ret=%d status=%d caller=%#lx #%u\n", self,
            graph_client_pid(self), r, *(int *)((char *)self + 0xe0),
            (unsigned long)((uintptr_t)__builtin_return_address(0) - slide), extra ? said_other : said);
    }
    return r;
}

static void
probe_graph_startdef(id self, SEL selector)
{
    static unsigned said, said_other;
    int extra = graph_is_extra(self);

    ((void (*)(id, SEL))original_graph_startdef)(self, selector);
    if (extra ? said_other < 40 : said < 16) {
        if (extra) {
            said_other++;
        } else {
            said++;
        }
        say("hakios: mediaserverd: probe graph startDeferred self=%p pid=%d status=%d caller=%#lx #%u\n", self,
            graph_client_pid(self), *(int *)((char *)self + 0xe0),
            (unsigned long)((uintptr_t)__builtin_return_address(0) - slide), extra ? said_other : said);
    }
}

static void
probe_graph_begin(id self, SEL selector)
{
    static unsigned said, said_other;
    int extra = graph_is_extra(self);

    if (extra ? said_other < 80 : said < 16) {
        if (extra) {
            said_other++;
        } else {
            said++;
        }
        say("hakios: mediaserverd: probe graph begin self=%p pid=%d caller=%#lx #%u\n", self,
            graph_client_pid(self), (unsigned long)((uintptr_t)__builtin_return_address(0) - slide),
            extra ? said_other : said);
    }
    ((void (*)(id, SEL))original_graph_begin)(self, selector);
}

static void
probe_graph_set_pid(id self, SEL selector, int pid)
{
    static unsigned said, said_other;
    int extra;

    graph_note_pid(self, pid);
    extra = graph_is_extra(self);
    if (extra ? said_other < 16 : said < 16) {
        if (extra) {
            said_other++;
        } else {
            said++;
        }
        say("hakios: mediaserverd: probe graph client pid=%d self=%p extra=%d\n", pid, self, extra);
    }
    ((void (*)(id, SEL, int))original_graph_set_pid)(self, selector, pid);
}

static void
probe_graph_set_appid(id self, SEL selector, id appid)
{
    static unsigned said, said_other;
    int extra = graph_is_extra(self);

    if (extra ? said_other < 8 : said < 16) {
        char desc[120];
        if (extra) {
            said_other++;
        } else {
            said++;
        }
        error_text(appid, desc, sizeof(desc));
        say("hakios: mediaserverd: probe graph client app=%s self=%p pid=%d extra=%d\n", desc, self,
            graph_client_pid(self), extra);
    }
    ((void (*)(id, SEL, id))original_graph_set_appid)(self, selector, appid);
}

static void
probe_graph_dealloc(id self, SEL selector)
{
    static unsigned said, said_other;
    int extra = graph_is_extra(self);
    int pid = graph_client_pid(self);

    if (extra ? said_other < 120 : said < 16) {
        if (extra) {
            said_other++;
        } else {
            said++;
        }
        say("hakios: mediaserverd: probe graph dealloc self=%p pid=%d status=%d extra=%d\n", self, pid,
            *(int *)((char *)self + 0xe0), extra);
    }
    graph_forget(self);
    ((void (*)(id, SEL))original_graph_dealloc)(self, selector);
}

/* shim-317: BWFigCaptureSession callbacks and startGraph error cold-path probes. */
static IMP original_fig_graph_prepare, original_fig_graph_resolve, original_fig_graph_src_start,
    original_fig_graph_finish, original_fig_first_frame;

static void
probe_fig_graph_prepare(id self, SEL selector, id graph)
{
    static unsigned said;

    if (said < 40) {
        said++;
        say("hakios: mediaserverd: probe fig session graphPrepare self=%p graph=%p pid=%d #%u\n", self, graph,
            graph != NULL ? graph_client_pid(graph) : -1, said);
    }
    ((void (*)(id, SEL, id))original_fig_graph_prepare)(self, selector, graph);
}

static void
probe_fig_graph_resolve(id self, SEL selector, id graph)
{
    static unsigned said;

    if (said < 40) {
        said++;
        say("hakios: mediaserverd: probe fig session graphResolve self=%p graph=%p pid=%d #%u\n", self, graph,
            graph != NULL ? graph_client_pid(graph) : -1, said);
    }
    ((void (*)(id, SEL, id))original_fig_graph_resolve)(self, selector, graph);
}

static void
probe_fig_graph_src_start(id self, SEL selector, id graph, id node, long error_code)
{
    static unsigned said;

    if (said < 40) {
        said++;
        say("hakios: mediaserverd: probe fig session sourceStart self=%p graph=%p node=%s errcode=%ld (0x%lx) #%u\n", self,
            graph, node != NULL ? object_getClassName(node) : "(null)", error_code, (unsigned long)error_code, said);
    }
    ((void (*)(id, SEL, id, id, long))original_fig_graph_src_start)(self, selector, graph, node, error_code);
}

static void
probe_fig_graph_finish(id self, SEL selector, id graph, int error_code)
{
    static unsigned said;

    if (said < 40) {
        said++;
        say("hakios: mediaserverd: probe fig session graphFinish self=%p graph=%p pid=%d errcode=%d (0x%x) #%u\n", self,
            graph, graph != NULL ? graph_client_pid(graph) : -1, error_code, (unsigned)error_code, said);
    }
    ((void (*)(id, SEL, id, int))original_fig_graph_finish)(self, selector, graph, error_code);
}

static void
probe_fig_first_frame(id self, SEL selector, id node, BOOL timed_out)
{
    static unsigned said;

    if (said < 20) {
        said++;
        say("hakios: mediaserverd: probe fig session firstFrame self=%p node=%s timedOut=%d #%u\n", self,
            node != NULL ? object_getClassName(node) : "(null)", timed_out, said);
    }
    ((void (*)(id, SEL, id, BOOL))original_fig_first_frame)(self, selector, node, timed_out);
}

static void
probe_sg_cold1(uintptr_t code)
{
    static unsigned said;

    if (said < 40) {
        said++;
        say("hakios: mediaserverd: probe startGraph fail cold1 check=%ld (%#lx) caller=%#lx #%u\n",
            (long)(intptr_t)code, (unsigned long)code,
            (unsigned long)((uintptr_t)__builtin_return_address(0) - slide), said);
    }
}

static IMP original_verify_cs;

static int
probe_verify_cs(id self, SEL selector, id output_id, id dict)
{
    static unsigned said;
    char name[96] = "?";
    char line[500] = "";
    int props = -1;
    int value;

    if (output_id != NULL && CFGetTypeID((CFTypeRef)output_id) == CFStringGetTypeID()) {
        CFStringGetCString((CFStringRef)output_id, name, sizeof(name), kCFStringEncodingUTF8);
    }
    if (dict != NULL && CFGetTypeID((CFTypeRef)dict) == CFDictionaryGetTypeID()) {
        CFStringRef d = CFCopyDescription((CFTypeRef)dict);
        if (d != NULL) {
            CFStringGetCString(d, line, sizeof(line), kCFStringEncodingUTF8);
            CFRelease(d);
        }
    }
    if (output_id != NULL) {
        props = ((int (*)(id, SEL, id))objc_msgSend)(self, sel_registerName("_colorSpacePropertiesForOuputID:"), output_id);
    }
    value = ((int (*)(id, SEL, id, id))original_verify_cs)(self, selector, output_id, dict);
    if (said < 30) {
        said++;
        say("hakios: mediaserverd: probe verifyCS output=%s props=%d result=%d dict=%s\n", name, props, value, line);
    }
    return value;
}

static void
probe_sg_cold2(uintptr_t code)
{
    static unsigned said;

    if (said < 40) {
        said++;
        say("hakios: mediaserverd: probe startGraph fail cold2 allocPools=%ld (%#lx) caller=%#lx #%u\n",
            (long)(intptr_t)code, (unsigned long)code,
            (unsigned long)((uintptr_t)__builtin_return_address(0) - slide), said);
    }
}

/*
 * The class methods replaced, each as soon as its class exists. `expected` is the unslid address
 * of the code in iOS 26.5.2 (CMCapture of the device's dyld shared cache): a method that is not what
 * it was is left alone. `original`, where there is one, keeps what was there (the vendor's: given as
 * it is wherever there is one, and where there is none, ours only with the kernel's camera or
 * flashlight).
 */
static id method_next_video_output(id self, SEL selector, int device_type);
static id method_next_video_output_shared(id self, SEL selector, int device_type, bool *shares);

static struct replacement {
	const char *class_name, *selector;
	uintptr_t expected;
	IMP replacement, *original;
	bool instance;                  /* an instance method, not a class method */
	bool done;
} replacements[] = {
	{ "BWCoreImageFilterRenderer", "prewarmPortraitFilterVersion:semanticStyleFilters:", 0x1ae7ae570UL,
	  (IMP)prewarm_portrait_filter, NULL, false, false },
	{ "BWFigCaptureDeviceVendor", "sharedCaptureDeviceVendor", 0x1ae2d0b34UL,
	  (IMP)shared_vendor, &original_shared_vendor, false, false },
	{ "BWAudioSourceNode", "start:", 0x1ae5e822cUL, (IMP)audio_source_start, &original_audio_source_start, true, false },
	{ "FigVideoCaptureConnectionConfiguration", "videoStabilizationMethod", 0x1ae3a58a8UL,
	  (IMP)video_stabilization_method, NULL, true, false },
	{ "FigVideoCaptureConnectionConfiguration", "videoStabilizationType", 0x1ae3a598cUL,
	  (IMP)video_stabilization_type, NULL, true, false },
	{ "FigCaptureStillImageSettings", "qualityPrioritization", 0x1ae495ce0UL,
	  (IMP)quality_prioritization, &original_quality_prioritization, true, false },
	{ "BWGNRNode", "renderSampleBuffer:forInput:", 0x1ae47e03cUL, (IMP)gnr_render, NULL, true, false },
	{ "BWNodeOutput", "emitSampleBuffer:", 0x1ae3f1500UL, (IMP)emit_sample_buffer, &original_emit_sample_buffer, true, false },
	{ "BWGraph", "connectOutput:toInput:pipelineStage:deferredAttach:", 0x1ae33f004UL,
	  (IMP)bwgraph_connect, &original_bwgraph_connect, true, false },
    { "BWGraph", "setErrorStatus:", 0x1ae397608UL, (IMP)probe_graph_set_error, &original_graph_set_error, true, false },
    { "BWGraph", "addNode:error:", 0x1ae33e63cUL, (IMP)probe_graph_add_node, &original_graph_add_node, true, false },
    { "BWGraph", "commitConfigurationWithID:error:", 0x1ae37d790UL, (IMP)probe_graph_commit, &original_graph_commit, true, false },
    { "BWGraph", "start:", 0x1ae393a58UL, (IMP)probe_graph_start, &original_graph_start, true, false },
    { "BWGraph", "stop:", 0x1ae614138UL, (IMP)probe_graph_stop, &original_graph_stop, true, false },
    { "BWGraph", "_resolveFormats:", 0x1ae37dae8UL, (IMP)probe_graph_resolve, &original_graph_resolve, true, false },
    { "BWGraph", "waitForStartOrCommitToComplete", 0x1ae615124UL, (IMP)probe_graph_wait, &original_graph_wait, true, false },
    { "BWGraph", "startDeferredSourceNodesIfNeeded", 0x1ae612ffcUL, (IMP)probe_graph_startdef, &original_graph_startdef, true, false },
    { "BWGraph", "beginConfiguration", 0x1ae615088UL, (IMP)probe_graph_begin, &original_graph_begin, true, false },
    { "BWGraph", "setClientPID:", 0x1ae6157a0UL, (IMP)probe_graph_set_pid, &original_graph_set_pid, true, false },
    { "BWGraph", "setClientApplicationID:", 0x1ae615734UL, (IMP)probe_graph_set_appid, &original_graph_set_appid, true, false },
    { "BWGraph", "dealloc", 0x1ae6123b4UL, (IMP)probe_graph_dealloc, &original_graph_dealloc, true, false },
    { "BWFigCaptureSession", "graphDidPrepareNodes:", 0x1ae3a6738UL, (IMP)probe_fig_graph_prepare, &original_fig_graph_prepare, true, false },
    { "BWFigCaptureSession", "graphDidResolveRetainedBufferCounts:", 0x1ae3898a4UL, (IMP)probe_fig_graph_resolve, &original_fig_graph_resolve, true, false },
    { "BWFigCaptureSession", "graph:didStartSourceNode:error:", 0x1ae3d58ccUL, (IMP)probe_fig_graph_src_start, &original_fig_graph_src_start, true, false },
    { "BWFigCaptureSession", "graph:didFinishStartingWithError:", 0x1ae5481b4UL, (IMP)probe_fig_graph_finish, &original_fig_graph_finish, true, false },
    { "BWFigCaptureSession", "imageQueueSinkNodeDidDisplayFirstFrame:timedOut:", 0x1ae548f5cUL, (IMP)probe_fig_first_frame, &original_fig_first_frame, true, false },
    { "BWMultiStreamCameraSourceNode", "_verifyColorSpacePropertiesForOutputID:matchVideoOutputsColorInfo:", 0x1ae391db0UL,
      (IMP)probe_verify_cs, &original_verify_cs, true, false },
	{ "BWMultiStreamCameraSourceNode", "_bytesPerOutputBufferForOutputConfiguration:outputID:", 0x1ae7a665cUL,
	  (IMP)bytes_per_output_buffer, NULL, true, false },
	{ "BWMultiStreamCameraSourceNodeConfiguration", "videoCaptureOutputEnabled", 0x1ae31d810UL,
	  (IMP)probe_video_capture_enabled, &original_video_capture_enabled, true, false },
	{ "BWMultiStreamCameraSourceNodeConfiguration", "previewOutputEnabled", 0x1ae3cf100UL,
	  (IMP)probe_preview_output_enabled, &original_preview_output_enabled, true, false },
	{ "BWMultiStreamCameraSourceNode", "videoCaptureOutput", 0x1ae3f1368UL,
	  (IMP)probe_source_video_output, &original_source_video_output, true, false },
	{ "BWMultiStreamCameraSourceNode", "previewOutput", 0x1ae3f1358UL,
	  (IMP)probe_source_preview_output, &original_source_preview_output, true, false },
	{ "FigCaptureMovieFileSinkHeadPipeline", "videoOutput", 0x1ae375e8cUL,
	  (IMP)probe_head_video_output, &original_head_video_output, true, false },
	{ "FigCaptureMovieFileSinkMiddlePipeline", "videoOutputForTailIndex:", 0x1ae378234UL,
	  (IMP)probe_middle_video_output, &original_middle_video_output, true, false },
    { "FigCaptureConnectionConfiguration", "connectionID", 0x1ae398238UL,
      (IMP)probe_conn_id, &original_conn_id, true, false },
    { "FigCaptureConnectionConfiguration", "underlyingDeviceType", 0x1ae398644UL,
      (IMP)probe_conn_device_type, &original_conn_device_type, true, false },
    { "FigCaptureCameraSourcePipeline", "nextVideoCaptureOutputForSourceDeviceType:", 0x1ae370b50UL,
      (IMP)method_next_video_output, &original_next_video_output, true, false },
    { "FigCaptureCameraSourcePipeline", "nextVideoCaptureOutputForSourceDeviceType:sharesBuffersWithOtherConnections:",
      0x1ae370950UL, (IMP)method_next_video_output_shared, &original_next_video_output_shared, true, false },
};

static id
bwoutput_consumer(id output)
{
    return output != NULL ? *(id *)((char *)output + 0x10) : nil;
}

static void
dump_class_ivars_once(id obj, const char *why)
{
    Class cls, c;
    static bool dumped;
    if (dumped || obj == NULL) {
        return;
    }
    dumped = true;
    cls = object_getClass(obj);
    for (c = cls; c != Nil; c = class_getSuperclass(c)) {
        unsigned count = 0, i;
        Ivar *ivars = class_copyIvarList(c, &count);
        say("hakios: mediaserverd: probe %s ivars of %s (%s): %u\n", why, class_getName(c),
            cls != Nil ? class_getName(cls) : "?", count);
        for (i = 0; i < count; i++) {
            say("hakios: mediaserverd: probe   +%#lx %s %s\n", (unsigned long)ivar_getOffset(ivars[i]),
                ivar_getName(ivars[i]), ivar_getTypeEncoding(ivars[i]));
        }
        if (ivars != NULL) {
            free(ivars);
        }
    }
}

static id
find_spare_fanout_output(id output)
{
    id connection, input, node, outputs, extended, picked = nil;
    const char *node_class;
    id arr_obj;
    id *carray = NULL;
    int i, count;

    if (output == NULL) {
        return nil;
    }
    connection = bwoutput_consumer(output);
    if (connection == NULL || *(uint8_t *)((char *)output + 0x18) == 0) {
        return nil;
    }
    input = *(id *)((char *)connection + 0x8);
    node = input != NULL ? *(id *)((char *)input + 0x38) : nil;
    node_class = node != NULL ? object_getClassName(node) : "(null)";
    say("hakios: mediaserverd: probe nextVideo output %p consumed by %s connection=%p input=%p node=%p class=%s\n",
        output, object_getClassName(connection), connection, input, node, node_class);
    if (node == NULL || strcmp(node_class, "BWFanOutNode") != 0) {
        return nil;
    }
    outputs = *(id *)((char *)node + 0x20);
    extended = *(id *)((char *)node + 0xa8);
    carray = *(id **)((char *)node + 0x80);
    count = *(int *)((char *)node + 0xa0);
    arr_obj = outputs;
    say("hakios: mediaserverd: probe BWFanOutNode nodeName=%s outputsObj=%s ext=%s cArray=%p count=%d\n",
        *(id *)((char *)node + 0x28) != NULL ? "named" : "nil",
        arr_obj != NULL ? object_getClassName(arr_obj) : "(null)",
        extended != NULL ? object_getClassName(extended) : "(null)", carray, count);
    if (carray != NULL && count > 0 && count < 32) {
        for (i = 0; i < count; i++) {
            id o = carray[i];
            id oc = bwoutput_consumer(o);
            say("hakios: mediaserverd: probe   fanout[%d] output=%p class=%s consumer=%p\n", i, o,
                o != NULL ? object_getClassName(o) : "(null)", oc);
            if (picked == nil && o != NULL && oc == nil) {
                picked = o;
            }
        }
    }
    if (outputs != NULL && CFGetTypeID((CFTypeRef)outputs) == CFArrayGetTypeID()) {
        CFIndex n = CFArrayGetCount((CFArrayRef)outputs), j;
        say("hakios: mediaserverd: probe   outputsObj count=%ld\n", (long)n);
        for (j = 0; j < n && j < 32; j++) {
            id o = (id)CFArrayGetValueAtIndex((CFArrayRef)outputs, j);
            id oc = bwoutput_consumer(o);
            say("hakios: mediaserverd: probe   objout[%ld] output=%p class=%s consumer=%p\n", (long)j, o,
                o != NULL ? object_getClassName(o) : "(null)", oc);
            if (picked == nil && o != NULL && oc == nil) {
                picked = o;
            }
        }
    }
    if (extended != NULL && CFGetTypeID((CFTypeRef)extended) == CFArrayGetTypeID()) {
        CFIndex n = CFArrayGetCount((CFArrayRef)extended), j;
        say("hakios: mediaserverd: probe   extObj count=%ld\n", (long)n);
        for (j = 0; j < n && j < 8; j++) {
            id o = (id)CFArrayGetValueAtIndex((CFArrayRef)extended, j);
            say("hakios: mediaserverd: probe   ext[%ld] output=%p class=%s consumer=%p\n", (long)j, o,
                o != NULL ? object_getClassName(o) : "(null)", bwoutput_consumer(o));
        }
    }
    if (picked != nil) {
        say("hakios: mediaserverd: probe picked spare fanout output=%p for nextVideo dev=%d\n", picked, 0);
    }
    return picked;
}

static id
hooked_next_video_output(id self, int device_type)
{
    id dict = *(id *)((char *)self + 0xc0);
    id value = nil;
    static unsigned said;

    dump_class_ivars_once(self, "FigCaptureCameraSourcePipeline");
    dump_methods_once();
    if (said == 0) {
        say("hakios: mediaserverd: probe srcpipe splitter=%p metadataFanOutDict=%p useCaptureForPreview=%u trueVideoCapture=%u\n",
            *(id *)((char *)self + 0x210), *(id *)((char *)self + 0x208),
            *(unsigned char *)((char *)self + 0x28), *(unsigned char *)((char *)self + 0x248));
    }
    if (dict != NULL) {
        id key = ((id (*)(Class, SEL, int))objc_msgSend)(objc_getClass("NSNumber"),
            sel_registerName("numberWithInt:"), device_type);
        value = ((id (*)(id, SEL, id))objc_msgSend)(dict, sel_registerName("objectForKeyedSubscript:"), key);
    }
    if (said < 80) {
        char v[80], k[120];
        id keys = dict != NULL ? ((id (*)(id, SEL))objc_msgSend)(dict, sel_registerName("allKeys")) : nil;
        said++;
        short_description(value, v, sizeof(v));
        short_description(keys, k, sizeof(k));
        say("hakios: mediaserverd: probe hooked nextVideo self=%p dc=%s dev=%d dict=%p keys=%s value=%s caller=%#lx\n",
            self, dict != NULL ? object_getClassName(dict) : "(null)", device_type, dict, k, v,
            (unsigned long)((uintptr_t)__builtin_return_address(0) - slide));
    }
    if (value == nil) {
        return nil;
    }
    if (CFGetTypeID((CFTypeRef)value) == CFArrayGetTypeID()) {
        CFIndex count = CFArrayGetCount((CFArrayRef)value);
        id output, spare;
        if (count <= 0) {
            return nil;
        }
        output = (id)CFArrayGetValueAtIndex((CFArrayRef)value, 0);
        spare = find_spare_fanout_output(output);
        if (spare != nil) {
            say("hakios: mediaserverd: probe nextVideo dev=%d returns spare fanout output=%p instead of %p caller=%#lx\n",
                device_type, spare, output, (unsigned long)((uintptr_t)__builtin_return_address(0) - slide));
            return spare;
        }
        return output;
    }
    return value;
}

static id
method_next_video_output(id self, SEL selector, int device_type)
{
    return hooked_next_video_output(self, device_type);
}

static id
method_next_video_output_shared(id self, SEL selector, int device_type, bool *shares)
{
    if (shares != NULL) {
        *shares = false;
    }
    return hooked_next_video_output(self, device_type);
}

static void
patch_next_video_output(void)
{
    static bool done;
    uintptr_t target = 0x1ae370b50UL + slide;
    uint32_t *p = (uint32_t *)target;
    uintptr_t page = target & ~(uintptr_t)0x3fff;
    uintptr_t func = (uintptr_t)&hooked_next_video_output;
    uint32_t adrp, add, br;

    if (done) {
        return;
    }
    done = true;
    if (p[0] != 0xb4000060 || p[1] != 0xd2800002 || p[2] != 0x17ffff7e || p[3] != 0xd65f03c0) {
        say("hakios: mediaserverd: nextVideo stub unexpected %08x %08x %08x %08x; not patched\n", p[0], p[1],
            p[2], p[3]);
        return;
    }
    {
        int64_t imm = (int64_t)((func >> 12) - (target >> 12));
        uint32_t immlo = (uint32_t)imm & 3;
        uint32_t immhi = ((uint32_t)(imm >> 2)) & 0x7ffff;
        uint32_t lo12 = (uint32_t)(func & 0xfff);
        adrp = 0x90000010U | (immlo << 29) | (immhi << 5);
        add = 0x91000210U | (lo12 << 10);
        br = 0xd61f0200U;
    }
    if (vm_protect(mach_task_self(), page, 0x4000, false, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY | VM_PROT_EXECUTE) != KERN_SUCCESS) {
        say("hakios: mediaserverd: nextVideo vm_protect rw failed\n");
        return;
    }
    p[0] = adrp;
    p[1] = add;
    p[2] = br;
    p[3] = 0xd503201fU;
    sys_icache_invalidate((void *)p, 16);
    if (vm_protect(mach_task_self(), page, 0x4000, false, VM_PROT_READ | VM_PROT_EXECUTE) != KERN_SUCCESS) {
        say("hakios: mediaserverd: nextVideo vm_protect rx failed\n");
    }
    say("hakios: mediaserverd: nextVideo stub at %#lx patched -> %#lx (%08x %08x %08x)\n", (unsigned long)target,
        (unsigned long)func, adrp, add, br);
}

static void
patch_metadata_sink_stub(void)
{
    static bool done;
    uintptr_t target = 0x1aeb88d80UL + slide;
    uint32_t *p = (uint32_t *)target;
    uintptr_t page = target & ~(uintptr_t)0x3fff;
    uintptr_t func = (uintptr_t)&hook_preview_metadata_sink_output;
    uint32_t adrp, add, br;

    if (done) {
        return;
    }
    done = true;
    {
        int64_t imm = (int64_t)((func >> 12) - (target >> 12));
        uint32_t immlo = (uint32_t)imm & 3;
        uint32_t immhi = ((uint32_t)(imm >> 2)) & 0x7ffff;
        uint32_t lo12 = (uint32_t)(func & 0xfff);
        adrp = 0x90000010U | (immlo << 29) | (immhi << 5);
        add = 0x91000210U | (lo12 << 10);
        br = 0xd61f0200U;
    }
    if (vm_protect(mach_task_self(), page, 0x4000, false, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY | VM_PROT_EXECUTE) != KERN_SUCCESS) {
        say("hakios: mediaserverd: metaSink vm_protect rw failed\n");
        return;
    }
    say("hakios: mediaserverd: metaSink stub at %#lx was %08x %08x %08x %08x -> %#lx\n", (unsigned long)target,
        p[0], p[1], p[2], p[3], (unsigned long)func);
    p[0] = adrp;
    p[1] = add;
    p[2] = br;
    p[3] = 0xd503201fU;
    sys_icache_invalidate((void *)p, 16);
    if (vm_protect(mach_task_self(), page, 0x4000, false, VM_PROT_READ | VM_PROT_EXECUTE) != KERN_SUCCESS) {
        say("hakios: mediaserverd: metaSink vm_protect rx failed\n");
    }
}

static void
patch_cold_stub(uintptr_t addr, uintptr_t func, const char *tag)
{
    uintptr_t target = addr + slide;
    uint32_t *p = (uint32_t *)target;
    uintptr_t page = target & ~(uintptr_t)0x3fff;
    uint32_t adrp, add, br;

    {
        int64_t imm = (int64_t)((func >> 12) - (target >> 12));
        uint32_t immlo = (uint32_t)imm & 3;
        uint32_t immhi = ((uint32_t)(imm >> 2)) & 0x7ffff;
        uint32_t lo12 = (uint32_t)(func & 0xfff);
        adrp = 0x90000010U | (immlo << 29) | (immhi << 5);
        add = 0x91000210U | (lo12 << 10);
        br = 0xd61f0200U;
    }
    if (vm_protect(mach_task_self(), page, 0x4000, false, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY | VM_PROT_EXECUTE) != KERN_SUCCESS) {
        say("hakios: mediaserverd: %s vm_protect rw failed\n", tag);
        return;
    }
    say("hakios: mediaserverd: %s at %#lx was %08x %08x %08x %08x -> %#lx\n", tag, (unsigned long)target,
        p[0], p[1], p[2], p[3], (unsigned long)func);
    p[0] = adrp;
    p[1] = add;
    p[2] = br;
    p[3] = 0xd503201fU;
    sys_icache_invalidate((void *)p, 16);
    if (vm_protect(mach_task_self(), page, 0x4000, false, VM_PROT_READ | VM_PROT_EXECUTE) != KERN_SUCCESS) {
        say("hakios: mediaserverd: %s vm_protect rx failed\n", tag);
    }
}

static int
probe_verify_all_bypass(id self)
{
    static unsigned said;

    if (said < 12) {
        id a = *(id *)((char *)self + 0x2e20);
        id b = *(id *)((char *)self + 0x2e40);
        id c = *(id *)((char *)self + 0x2e58);
        int props = *(int *)((char *)self + 0x178);
        char na[64] = "?", nb[64] = "?", nc[64] = "?";

        said++;
        if (a != NULL && CFGetTypeID((CFTypeRef)a) == CFStringGetTypeID()) {
            CFStringGetCString((CFStringRef)a, na, sizeof(na), kCFStringEncodingUTF8);
        }
        if (b != NULL && CFGetTypeID((CFTypeRef)b) == CFStringGetTypeID()) {
            CFStringGetCString((CFStringRef)b, nb, sizeof(nb), kCFStringEncodingUTF8);
        }
        if (c != NULL && CFGetTypeID((CFTypeRef)c) == CFStringGetTypeID()) {
            CFStringGetCString((CFStringRef)c, nc, sizeof(nc), kCFStringEncodingUTF8);
        }
        say("hakios: mediaserverd: probe verifyAll bypass props=%d ids=%s,%s,%s\n", props, na, nb, nc);
    }
    return 0;
}

static void
patch_verify_all_bypass(void)
{
    static bool done;

    if (done) {
        return;
    }
    done = true;
    patch_cold_stub(0x1ae391c00UL, (uintptr_t)&probe_verify_all_bypass, "verifyColorSpaceAll");
}

static void
patch_startgraph_cold_probes(void)
{
    static bool done;

    if (done) {
        return;
    }
    done = true;
    patch_cold_stub(0x1ae757b94UL, (uintptr_t)&probe_sg_cold1, "startGraph cold1");
    patch_cold_stub(0x1ae757bc8UL, (uintptr_t)&probe_sg_cold2, "startGraph cold2");
}

static void
image_added(__unused const struct mach_header *header, __unused intptr_t image_slide)
{
	install_number_object_for_key();
    install_dict_set_probe();
    install_preview_metadata_hook();
    install_preview_session_probes();
    patch_metadata_sink_stub();
	for (size_t i = 0; i < sizeof(replacements) / sizeof(replacements[0]); i++) {
		struct replacement *r = &replacements[i];
		Class cls;
		Method method;
		IMP original;

		if (r->done || (cls = objc_getClass(r->class_name)) == NULL) {
			continue;
		}
		method = r->instance ? class_getInstanceMethod(cls, sel_registerName(r->selector)) :
		    class_getClassMethod(cls, sel_registerName(r->selector));
		original = method ? method_getImplementation(method) : NULL;
		if (original == NULL || (uintptr_t)original != r->expected + slide) {
			static unsigned char warned[64];
			if (i < sizeof(warned) && !warned[i]) {
				warned[i] = 1;
				say("hakios: %c[%s %s]: found %#lx, expected %#lx; will retry on later image load\n", r->instance ? '-' : '+',
				    r->class_name, r->selector,
				    original ? (uintptr_t)original - slide : 0, r->expected);
			}
			continue;
		}
		if (r->original != NULL) {
			*r->original = original;
		}
		method_setImplementation(method, r->replacement);
		r->done = true;
		say("hakios: mediaserverd: %c[%s %s] replaced\n", r->instance ? '-' : '+', r->class_name, r->selector);
	}
	install_bw_diag();
}

__attribute__((constructor))
static void
hakios_media_init(void)
{
	const char *name = getprogname();
	size_t length = 0;

	if (name == NULL || (strcmp(name, "mediaserverd") != 0 && strcmp(name, "cameracaptured") != 0)) {
		return;
	}
	redirect_stderr_to_log();
	install_number_object_for_key();
	slide = (uintptr_t)_dyld_get_shared_cache_range(&length) - CACHE_BASE;
	say("hakios: %s: library loaded (pid=%d, slide=%#lx, cache=%#lx)\n", name, getpid(), (unsigned long)slide,
	    (unsigned long)(slide + CACHE_BASE));
    patch_next_video_output();
    patch_startgraph_cold_probes();
    patch_verify_all_bypass();
	torch = open("/dev/hakios-torch", O_WRONLY);
	camera = access("/dev/hakios-camera", F_OK) == 0;
	if (torch >= 0) {
		flashlight_classes();
		say("hakios: mediaserverd: the kernel has a flashlight (/dev/hakios-torch)\n");
	}
	if (camera) {
		say("hakios: mediaserverd: the kernel has a camera (/dev/hakios-camera)\n");
		register_hevc_encoder();
	}
	_dyld_register_func_for_add_image(image_added);         /* also called for every image already there */
}

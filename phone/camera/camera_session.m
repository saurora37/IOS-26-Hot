/*
 * camera_session: exercise the AVFoundation capture path on HackiOS:
 * device -> AVCaptureDeviceInput -> AVCaptureSession -> AVCaptureVideoDataOutput.
 * Prints authorization/format/session state and sample-buffer callbacks to stderr
 * so it can run as a launchd daemon and be read back from its log file.
 */
#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#include <stdarg.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

static volatile int g_frames, g_drops;
static AVCaptureSession *g_session;

static void
logline(const char *fmt, ...)
{
	va_list ap;
	struct timespec ts;
	double t;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	t = ts.tv_sec + ts.tv_nsec / 1e9;
	va_start(ap, fmt);
	fprintf(stderr, "camera_session[%.3f]: ", t);
	vfprintf(stderr, fmt, ap);
	fprintf(stderr, "\n");
	fflush(stderr);
	va_end(ap);
}

@interface SessionProbe : NSObject <AVCaptureVideoDataOutputSampleBufferDelegate>
@end

@implementation SessionProbe
- (void)captureOutput:(AVCaptureOutput *)output didOutputSampleBuffer:(CMSampleBufferRef)sb fromConnection:(AVCaptureConnection *)conn
{
	(void)output; (void)conn;
	int n = ++g_frames;
	if (n <= 5 || n % 30 == 0) {
		CVImageBufferRef ib = CMSampleBufferGetImageBuffer(sb);
		CMTime pts = CMSampleBufferGetPresentationTimeStamp(sb);
		if (ib != NULL) {
			logline("frame %d: %zux%zu fmt=%c%c%c%c pts=%lld/%d", n,
			    CVPixelBufferGetWidth(ib), CVPixelBufferGetHeight(ib),
			    (int)(CVPixelBufferGetPixelFormatType(ib) >> 24) & 0xff,
			    (int)(CVPixelBufferGetPixelFormatType(ib) >> 16) & 0xff,
			    (int)(CVPixelBufferGetPixelFormatType(ib) >> 8) & 0xff,
			    (int)CVPixelBufferGetPixelFormatType(ib) & 0xff,
			    (long long)pts.value, pts.timescale);
		} else {
			logline("frame %d: no image buffer (pts=%lld/%d)", n, (long long)pts.value, pts.timescale);
		}
	}
}

- (void)captureOutput:(AVCaptureOutput *)output didDropSampleBuffer:(CMSampleBufferRef)sb fromConnection:(AVCaptureConnection *)conn
{
	(void)output; (void)sb; (void)conn;
	int n = ++g_drops;
	if (n <= 5 || n % 30 == 0) {
		logline("dropped sample buffer %d", n);
	}
}
@end

int
main(void)
{
	@autoreleasepool {
		setvbuf(stdout, NULL, _IOLBF, 0);
		setvbuf(stderr, NULL, _IONBF, 0);
		logline("start");

		AVAuthorizationStatus auth = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeVideo];
		logline("auth status: %ld", (long)auth);

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
		NSArray *devices = [AVCaptureDevice devicesWithMediaType:AVMediaTypeVideo];
#pragma clang diagnostic pop
		logline("video devices: %lu", (unsigned long)devices.count);
		for (AVCaptureDevice *d in devices) {
			logline("  %s id=%s position=%ld formats=%lu active=%s", d.localizedName.UTF8String,
			    d.uniqueID.UTF8String, (long)d.position, (unsigned long)d.formats.count,
			    d.activeFormat.description.UTF8String);
		}

		AVCaptureDevice *device = [AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeVideo];
		if (device == nil) {
			logline("no default video device");
			return 1;
		}
		logline("default: %s formats=%lu activeFormat=%s", device.localizedName.UTF8String,
		    (unsigned long)device.formats.count, device.activeFormat.description.UTF8String);
		for (NSUInteger i = 0; i < device.formats.count; i++) {
			logline("  fmt[%lu] %s", (unsigned long)i, [device.formats[i] description].UTF8String);
		}

		if (device.formats.count > 0) {
			NSError *err = nil;
			BOOL locked = [device lockForConfiguration:&err];
			logline("lockForConfiguration: %d%s%s", locked, locked ? "" : " err=",
			    (!locked && err != nil) ? err.localizedDescription.UTF8String : "");
			if (locked) {
				@try {
					[device setActiveFormat:device.formats.firstObject];
					logline("setActiveFormat first -> activeFormat=%s", device.activeFormat.description.UTF8String);
				} @catch (NSException *e) {
					logline("setActiveFormat raised %s: %s", e.name.UTF8String, e.reason.UTF8String);
				}
				[device unlockForConfiguration];
			}
		}

		NSError *err = nil;
		AVCaptureDeviceInput *input = [AVCaptureDeviceInput deviceInputWithDevice:device error:&err];
		if (input == nil) {
			logline("AVCaptureDeviceInput failed: %s", err != nil ? err.localizedDescription.UTF8String : "(nil error)");
			return 1;
		}
		logline("deviceInput made: %s", input.description.UTF8String);

		AVCaptureSession *session = [[AVCaptureSession alloc] init];
		g_session = session;
		logline("session made; preset=%s", session.sessionPreset.UTF8String);
		if ([session canSetSessionPreset:AVCaptureSessionPresetHigh]) {
			session.sessionPreset = AVCaptureSessionPresetHigh;
			logline("session preset set: %s", session.sessionPreset.UTF8String);
		} else {
			logline("session cannot set preset High");
		}
		if ([session canAddInput:input]) {
			[session addInput:input];
			logline("input added");
		} else {
			logline("cannot add input");
		}

		AVCaptureVideoDataOutput *output = [[AVCaptureVideoDataOutput alloc] init];
		output.alwaysDiscardsLateVideoFrames = YES;
		output.videoSettings = @{(id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange)};
		SessionProbe *probe = [[SessionProbe alloc] init];
		dispatch_queue_t q = dispatch_queue_create("camera.session.probe", NULL);
		[output setSampleBufferDelegate:probe queue:q];
		if ([session canAddOutput:output]) {
			[session addOutput:output];
			logline("output added");
		} else {
			logline("cannot add output");
		}
		logline("connections: %lu", (unsigned long)output.connections.count);
		for (AVCaptureConnection *c in output.connections) {
			logline("  connection enabled=%d active=%d videoMirrored=%d", c.enabled, c.active, c.videoMirrored);
		}

		NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
		[nc addObserverForName:AVCaptureSessionRuntimeErrorNotification object:session queue:nil usingBlock:^(NSNotification *n) {
			NSError *e = n.userInfo[AVCaptureSessionErrorKey];
			logline("notification RuntimeError: %s", e != nil ? e.localizedDescription.UTF8String : "(none)");
		}];
		[nc addObserverForName:AVCaptureSessionWasInterruptedNotification object:session queue:nil usingBlock:^(NSNotification *n) {
			logline("notification WasInterrupted reason=%s", [n.userInfo[AVCaptureSessionInterruptionReasonKey] description].UTF8String);
		}];
		[nc addObserverForName:AVCaptureSessionInterruptionEndedNotification object:session queue:nil usingBlock:^(NSNotification *n) {
			logline("notification InterruptionEnded");
		}];
		[nc addObserverForName:AVCaptureSessionDidStartRunningNotification object:session queue:nil usingBlock:^(NSNotification *n) {
			logline("notification DidStartRunning");
		}];
		[nc addObserverForName:AVCaptureSessionDidStopRunningNotification object:session queue:nil usingBlock:^(NSNotification *n) {
			logline("notification DidStopRunning");
		}];

		dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
			struct timespec a, b;
			clock_gettime(CLOCK_MONOTONIC, &a);
			logline("startRunning begin");
			[session startRunning];
			clock_gettime(CLOCK_MONOTONIC, &b);
			double dt = (b.tv_sec - a.tv_sec) + (b.tv_nsec - a.tv_nsec) / 1e9;
			logline("startRunning returned after %.3fs running=%d", dt, session.isRunning);
		});

		for (int s = 1; s <= 15; s++) {
			sleep(1);
			if (s == 5 || s == 10) {
				logline("t=%ds running=%d frames=%d drops=%d activeFormat=%s", s, session.isRunning, g_frames, g_drops,
				    device.activeFormat.description.UTF8String);
			}
		}
		logline("summary: running=%d frames=%d drops=%d activeFormat=%s", session.isRunning, g_frames, g_drops,
		    device.activeFormat.description.UTF8String);
		dispatch_semaphore_t sem = dispatch_semaphore_create(0);
		dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
			logline("stopRunning begin");
			[session stopRunning];
			logline("stopRunning done running=%d", session.isRunning);
			dispatch_semaphore_signal(sem);
		});
		dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC));
		logline("end frames=%d drops=%d", g_frames, g_drops);
	}
	return 0;
}

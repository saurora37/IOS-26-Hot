/*
 * open_camera: ask SpringBoard/LaunchServices to open Camera.app in a real
 * application context (instead of running Camera as a launchd daemon).
 */
#import <Foundation/Foundation.h>
#import <objc/runtime.h>
#import <objc/message.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static void
logline(const char *fmt, ...)
{
	va_list ap;
	char buf[512];
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	fprintf(stderr, "open_camera: %s\n", buf);
	fflush(stderr);
	fsync(fileno(stderr));
}

int
main(int argc, char **argv)
{
	@autoreleasepool {
		const char *bundle = (argc > 1) ? argv[1] : "com.apple.camera";
		int delay = (argc > 2) ? atoi(argv[2]) : 24;
		if (delay > 0) {
			logline("waiting %ds for SpringBoard", delay);
			sleep(delay);
		}
		Class wsClass = objc_getClass("LSApplicationWorkspace");
		logline("LSApplicationWorkspace class=%p", wsClass);
		BOOL opened = NO;
		if (wsClass != Nil) {
			id ws = ((id (*)(id, SEL))objc_msgSend)((id)wsClass, sel_registerName("defaultWorkspace"));
			logline("defaultWorkspace=%p", ws);
			if (ws != nil) {
				opened = ((BOOL (*)(id, SEL, id))objc_msgSend)(ws,
				    sel_registerName("openApplicationWithBundleID:"),
				    [NSString stringWithUTF8String:bundle]);
				logline("openApplicationWithBundleID:%s -> %d", bundle, opened);
				fsync(fileno(stderr));
			}
		}
		if (!opened) {
			Class fbClass = objc_getClass("FBSSystemService");
			logline("FBSSystemService class=%p", fbClass);
			if (fbClass != Nil) {
				id svc = ((id (*)(id, SEL))objc_msgSend)((id)fbClass, sel_registerName("sharedService"));
				logline("sharedService=%p", svc);
				if (svc != nil) {
					((void (*)(id, SEL, id, id, id))objc_msgSend)(svc,
					    sel_registerName("openApplication:options:withResult:"),
					    [NSString stringWithUTF8String:bundle], @{},
					    ^(NSError *error, id result) {
						logline("FBS result error=%s result=%s",
						    error ? error.localizedDescription.UTF8String : "(nil)",
						    result ? [[result description] UTF8String] : "(nil)");
					    });
				}
			}
		}
		logline("done");
		sleep(2);
	}
	return 0;
}

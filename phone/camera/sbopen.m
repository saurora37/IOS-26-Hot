/*
 * libsbopen.dylib: injected into SpringBoard so the Camera.app open request
 * comes from a trusted application process instead of an unentitled CLI
 * (FBSSystemService rejects CLI opens with "Request is not trusted").
 */
#import <Foundation/Foundation.h>
#import <objc/runtime.h>
#import <objc/message.h>
#import <dispatch/dispatch.h>
#import <dlfcn.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <unistd.h>

static void
sblog(const char *fmt, ...)
{
	va_list ap;
	char buf[512];
	int fd;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	fd = open("/private/var/local/sbopen.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
	if (fd >= 0) {
		dprintf(fd, "sbopen[%d]: %s\n", getpid(), buf);
		fsync(fd);
		close(fd);
	}
}

static void
try_sbs_launch(void)
{
	void *h = dlopen("/System/Library/PrivateFrameworks/SpringBoardServices.framework/SpringBoardServices", RTLD_NOW);
	typedef int (*sbs_launch_fn)(CFStringRef identifier, Boolean suspended);
	sbs_launch_fn fn = (sbs_launch_fn)dlsym(h != NULL ? h : RTLD_DEFAULT, "SBSLaunchApplicationWithIdentifier");
	sblog("SBSLaunchApplicationWithIdentifier=%p", fn);
	if (fn != NULL) {
		int rc = fn(CFSTR("com.apple.camera"), false);
		sblog("SBSLaunchApplicationWithIdentifier(com.apple.camera) rc=%d", rc);
	}
}

static void
try_ui_open_url(void)
{
	Class ui = objc_getClass("UIApplication");
	if (ui == Nil) {
		sblog("UIApplication class missing");
		return;
	}
	id app = ((id (*)(id, SEL))objc_msgSend)((id)ui, sel_registerName("sharedApplication"));
	sblog("UIApplication sharedApplication=%p", app);
	if (app != nil) {
		NSURL *u = [NSURL URLWithString:@"camera://"];
		((void (*)(id, SEL, id))objc_msgSend)(app, sel_registerName("openURL:"), u);
		sblog("openURL camera:// sent");
	}
}

static void
attempt_open(int n)
{
	@autoreleasepool {
		sblog("attempt %d begin", n);
		BOOL opened = NO;
		Class wsClass = objc_getClass("LSApplicationWorkspace");
		sblog("LSApplicationWorkspace class=%p", wsClass);
		if (wsClass != Nil) {
			id ws = ((id (*)(id, SEL))objc_msgSend)((id)wsClass, sel_registerName("defaultWorkspace"));
			sblog("defaultWorkspace=%p", ws);
			if (ws != nil) {
				opened = ((BOOL (*)(id, SEL, id))objc_msgSend)(ws,
				    sel_registerName("openApplicationWithBundleID:"),
				    [NSString stringWithUTF8String:"com.apple.camera"]);
				sblog("openApplicationWithBundleID:com.apple.camera -> %d", opened);
			}
		}
		if (!opened) {
			try_sbs_launch();
		}
		if (!opened && n >= 3) {
			try_ui_open_url();
		}
		if (!opened && n < 3) {
			sblog("attempt %d failed; retrying in 20s", n);
			dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(20 * NSEC_PER_SEC)),
			    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
				attempt_open(n + 1);
			});
		} else {
			sblog("attempt %d done opened=%d", n, opened);
		}
	}
}

__attribute__((constructor)) static void
sbopen_init(void)
{
	sblog("ctor pid=%d", getpid());
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(25 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		attempt_open(1);
	});
}

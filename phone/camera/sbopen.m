/*
 * libsbopen.dylib: injected into SpringBoard to diagnose and drive
 * Camera.app launch through FrontBoard / LaunchServices.
 */
#import <Foundation/Foundation.h>
#import <objc/runtime.h>
#import <objc/message.h>
#import <dispatch/dispatch.h>
#import <dlfcn.h>
#import <fcntl.h>
#import <stdarg.h>
#import <stdio.h>
#import <string.h>
#import <unistd.h>

static void
sblog(const char *fmt, ...)
{
	va_list ap;
	char buf[1024];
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
log_encoding(id obj, const char *selname)
{
	SEL s = sel_registerName(selname);
	if (obj == nil || ![obj respondsToSelector:s]) {
		sblog("encoding %s: missing", selname);
		return;
	}
	Method m = class_getInstanceMethod(object_getClass(obj), s);
	if (m == NULL)
		m = class_getClassMethod(object_getClass(obj), s);
	sblog("encoding %s: %s", selname, m ? method_getTypeEncoding(m) : "(null)");
}

static void
describe_error(const char *tag, id err)
{
	if (err == nil) {
		sblog("%s err=nil", tag);
		return;
	}
	@try {
		sblog("%s err=%s", tag, [[err description] UTF8String]);
		sblog("%s domain=%s code=%ld", tag,
		    [[err domain] UTF8String], (long)[err code]);
		sblog("%s userInfo=%s", tag,
		    [[[err userInfo] description] UTF8String]);
	} @catch (id e) {
		sblog("%s error introspection failed", tag);
	}
}

static id
get_ws(void)
{
	Class wsClass = objc_getClass("LSApplicationWorkspace");
	if (wsClass == Nil)
		return nil;
	SEL s = sel_registerName("defaultWorkspace");
	if (!class_respondsToSelector(object_getClass((id)wsClass), s))
		return nil;
	return ((id (*)(id, SEL))objc_msgSend)((id)wsClass, s);
}

static void
try_fbs_1arg(NSString *bid, const char *tag)
{
	void *h = dlopen("/System/Library/PrivateFrameworks/FrontBoardServices.framework/FrontBoardServices", RTLD_NOW);
	Class svcClass = objc_getClass("FBSOpenApplicationService");
	Class optClass = objc_getClass("FBSOpenApplicationOptions");
	sblog("FBS %s handle=%p svcClass=%p optClass=%p", tag, h, svcClass, optClass);
	if (svcClass == Nil)
		return;
	id svc = ((id (*)(id, SEL))objc_msgSend)((id)svcClass, sel_registerName("serviceWithDefaultShellEndpoint"));
	id opts = nil;
	if (optClass != Nil && class_respondsToSelector(object_getClass((id)optClass), sel_registerName("optionsWithDictionary:")))
		opts = ((id (*)(id, SEL, id))objc_msgSend)((id)optClass, sel_registerName("optionsWithDictionary:"), @{});
	sblog("FBS %s service=%p options=%p bid=%s", tag, svc, opts, [bid UTF8String]);
	if (svc == nil)
		return;
	void (^completion)(id) = [^(id err) {
		sblog("FBS %s completion arg0=%p", tag, err);
		if (err != nil && (uintptr_t)err > 0x1000)
			describe_error(tag, err);
	} copy];
	((void (*)(id, SEL, id, id, id))objc_msgSend)(svc,
	    sel_registerName("openApplication:withOptions:completion:"), bid, opts, completion);
}

static void
try_fbs_raw(NSString *bid, const char *tag)
{
	void *h = dlopen("/System/Library/PrivateFrameworks/FrontBoardServices.framework/FrontBoardServices", RTLD_NOW);
	Class svcClass = objc_getClass("FBSOpenApplicationService");
	Class optClass = objc_getClass("FBSOpenApplicationOptions");
	if (svcClass == Nil)
		return;
	id svc = ((id (*)(id, SEL))objc_msgSend)((id)svcClass, sel_registerName("serviceWithDefaultShellEndpoint"));
	id opts = nil;
	if (optClass != Nil && class_respondsToSelector(object_getClass((id)optClass), sel_registerName("optionsWithDictionary:")))
		opts = ((id (*)(id, SEL, id))objc_msgSend)((id)optClass, sel_registerName("optionsWithDictionary:"), @{});
	void (^completion)(id, id) = [^(id a, id b) {
		sblog("FBSRAW %s completion raw0=%p raw1=%p", tag, a, b);
	} copy];
	sblog("FBSRAW %s calling service=%p opts=%p", tag, svc, opts);
	((void (*)(id, SEL, id, id, id))objc_msgSend)(svc,
	    sel_registerName("openApplication:withOptions:completion:"), bid, opts, completion);
}

static void
try_fbssystem(NSString *bid, const char *tag)
{
	Class fbClass = objc_getClass("FBSSystemService");
	sblog("FBSSystemService %s class=%p", tag, fbClass);
	if (fbClass == Nil)
		return;
	id svc = ((id (*)(id, SEL))objc_msgSend)((id)fbClass, sel_registerName("sharedService"));
	sblog("FBSSystemService %s service=%p", tag, svc);
	if (svc == nil)
		return;
	log_encoding(svc, "openApplication:options:withResult:");
	void (^resultBlock)(id, id) = [^(id err, id result) {
		sblog("FBSSystemService %s completion err=%p result=%p", tag, err, result);
		if (err != nil && (uintptr_t)err > 0x1000)
			describe_error(tag, err);
		if (result != nil && (uintptr_t)result > 0x1000) {
			@try {
				sblog("FBSSystemService %s result=%s", tag, [[result description] UTF8String]);
			} @catch (id e) {}
		}
	} copy];
	((void (*)(id, SEL, id, id, id))objc_msgSend)(svc,
	    sel_registerName("openApplication:options:withResult:"), bid, @{}, resultBlock);
}

static void
try_ls_url(const char *tag)
{
	id ws = get_ws();
	if (ws == nil)
		return;
	NSURL *u = [NSURL URLWithString:@"camera://"];
	for (const char *selname = "openSensitiveURL:withOptions:error:";
	    selname != NULL; selname = strcmp(selname, "openSensitiveURL:withOptions:error:") == 0 ? "openURL:withOptions:error:" : NULL) {
		SEL s = sel_registerName(selname);
		if (![ws respondsToSelector:s])
			continue;
		log_encoding(ws, selname);
		NSError *err = nil;
		BOOL ok = ((BOOL (*)(id, SEL, id, id, NSError **))objc_msgSend)(ws, s, u, @{}, &err);
		sblog("LS %s %s -> %d", tag, selname, ok);
		describe_error(tag, err);
	}
}

__attribute__((constructor)) static void
sbopen_init(void)
{
	sblog("ctor pid=%d", getpid());
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(20 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			try_fbs_1arg(@"com.apple.Preferences", "fbs1-settings");
			try_fbs_raw(@"com.apple.Preferences", "fbsraw-settings");
			try_fbssystem(@"com.apple.Preferences", "fbsys-settings");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(35 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			try_fbs_1arg(@"com.apple.camera", "fbs1-camera");
			try_fbs_raw(@"com.apple.camera", "fbsraw-camera");
			try_fbssystem(@"com.apple.camera", "fbsys-camera");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(50 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			try_ls_url("ls-url-camera");
		}
	});
}

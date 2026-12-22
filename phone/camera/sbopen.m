/*
 * libsbopen.dylib: injected into the real SpringBoard (pid runs as mobile)
 * via launchd EnvironmentVariables (and/or exec inject) to unlock the lock
 * screen and open Camera.  Fixes:
 *  - class method lookup must use class_getClassMethod() (previous
 *    class_respondsToSelector(cls) tested instance methods and got NULL, so
 *    SBLockScreenManager was never fetched).
 *  - log lock state via isLockScreenShowing / isUILocked.
 *  - unlock via SBLockScreenManager unlockUIFromSource:withOptions: or
 *    unlockWithCompletionHandler: on main thread, in addition to the kernel
 *    synthetic swipe.  Then launch Camera through FBS/FBSSystem/LS.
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
#import <sys/stat.h>
#import <sys/socket.h>
#import <netinet/in.h>
#import <arpa/inet.h>
#import <errno.h>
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
	fd = open("/private/var/local/sbopen_sb.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
	if (fd >= 0) {
		dprintf(fd, "sbopen[%d]: %s\n", getpid(), buf);
		fsync(fd);
		close(fd);
	}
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
	} @catch (id e) {
		sblog("%s error introspection failed", tag);
	}
}

static void
dump_methods(const char *clsname)
{
	Class cls = objc_getClass(clsname);
	if (cls == Nil) {
		sblog("CLASS %s=nil", clsname);
		return;
	}
	unsigned int n = 0;
	Method *ms = class_copyMethodList(object_getClass((id)cls), &n);
	sblog("CLASS %s=%p class_methods=%u", clsname, cls, n);
	for (unsigned int i = 0; i < n; i++) {
		const char *nm = sel_getName(method_getName(ms[i]));
		if (strstr(nm, "shared") || strstr(nm, "lock") || strstr(nm, "unlock") ||
		    strstr(nm, "show") || strstr(nm, "screen") || strstr(nm, "passcode") ||
		    strstr(nm, "instance") || strstr(nm, "Manager") || strstr(nm, "UI"))
			sblog("CM %s", nm);
	}
	free(ms);

	n = 0;
	ms = class_copyMethodList(cls, &n);
	sblog("CLASS %s instance_methods=%u", clsname, n);
	int shown = 0;
	for (unsigned int i = 0; i < n && shown < 200; i++) {
		const char *nm = sel_getName(method_getName(ms[i]));
		if (strstr(nm, "lock") || strstr(nm, "unlock") || strstr(nm, "show") ||
		    strstr(nm, "passcode") || strstr(nm, "screen") || strstr(nm, "UI") ||
		    strstr(nm, "dismiss") || strstr(nm, "present") || strstr(nm, "finish") ||
		    strstr(nm, "start")) {
			sblog("IM %s", nm);
			shown++;
		}
	}
	free(ms);
}

static id
lock_manager(void)
{
	Class cls = objc_getClass("SBLockScreenManager");
	if (cls == Nil) {
		sblog("LM SBLockScreenManager=nil");
		return nil;
	}
	const char *names[] = { "sharedInstance", "sharedInstanceIfExists", "sharedManager", NULL };
	for (int i = 0; names[i]; i++) {
		SEL sel = sel_registerName(names[i]);
		Method cm = class_getClassMethod(cls, sel);
		sblog("LM class_method %s -> %p", names[i], cm);
		if (cm != NULL) {
			id mgr = ((id (*)(id, SEL))objc_msgSend)((id)cls, sel);
			sblog("LM %s -> %p", names[i], mgr);
			if (mgr != nil)
				return mgr;
		}
	}
	return nil;
}

static BOOL
read_bool(id obj, const char *selname, int *out)
{
	SEL sel = sel_registerName(selname);
	if (obj == nil || ![obj respondsToSelector:sel]) {
		*out = -2;
		return NO;
	}
	BOOL v = ((BOOL (*)(id, SEL))objc_msgSend)(obj, sel);
	*out = v ? 1 : 0;
	return YES;
}

static void
log_lock_state(const char *tag)
{
	id mgr = lock_manager();
	if (mgr == nil) {
		sblog("LOCK %s mgr=nil", tag);
		return;
	}
	int showing = -9, uilocked = -9;
	read_bool(mgr, "isLockScreenShowing", &showing);
	read_bool(mgr, "isUILocked", &uilocked);
	sblog("LOCK %s mgr=%p isLockScreenShowing=%d isUILocked=%d", tag, mgr, showing, uilocked);
}

static void
try_unlock_api(const char *tag)
{
	id mgr = lock_manager();
	if (mgr == nil) {
		sblog("UNLOCK %s mgr=nil", tag);
		return;
	}
	SEL s1 = sel_registerName("unlockUIFromSource:withOptions:");
	SEL s2 = sel_registerName("unlockWithCompletionHandler:");
	sblog("UNLOCK %s mgr=%p has_unlockUIFromSource=%d has_unlockWithCompletionHandler=%d",
	    tag, mgr, [mgr respondsToSelector:s1] ? 1 : 0,
	    [mgr respondsToSelector:s2] ? 1 : 0);
	if ([mgr respondsToSelector:s1]) {
		((void (*)(id, SEL, int, id))objc_msgSend)(mgr, s1, 0, nil);
		sblog("UNLOCK %s called unlockUIFromSource:0 withOptions:nil", tag);
	}
	if ([mgr respondsToSelector:s2]) {
		((void (*)(id, SEL, id))objc_msgSend)(mgr, s2, nil);
		sblog("UNLOCK %s called unlockWithCompletionHandler:nil", tag);
	}
	int showing = -9, uilocked = -9;
	read_bool(mgr, "isLockScreenShowing", &showing);
	read_bool(mgr, "isUILocked", &uilocked);
	sblog("UNLOCK %s after: isLockScreenShowing=%d isUILocked=%d", tag, showing, uilocked);
}

static int
udp_send_cmd(const char *cmd)
{
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0) {
		sblog("UDP '%s' socket failed errno=%d", cmd, errno);
		return -1;
	}
	struct sockaddr_in dst;
	memset(&dst, 0, sizeof(dst));
	dst.sin_len = sizeof(dst);
	dst.sin_family = AF_INET;
	dst.sin_port = htons(5141);
	dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	ssize_t n = sendto(fd, cmd, strlen(cmd), 0, (struct sockaddr *)&dst, sizeof(dst));
	int err = errno;
	close(fd);
	sblog("UDP '%s' -> %zd errno=%d", cmd, n, err);
	return (int)n;
}

static void
try_fbs_open(NSString *bid, const char *tag)
{
	void *h = dlopen("/System/Library/PrivateFrameworks/FrontBoardServices.framework/FrontBoardServices", RTLD_NOW);
	Class svcClass = objc_getClass("FBSOpenApplicationService");
	Class optClass = objc_getClass("FBSOpenApplicationOptions");
	sblog("FBS %s handle=%p svcClass=%p optClass=%p", tag, h, svcClass, optClass);
	if (svcClass == Nil)
		return;
	id svc = ((id (*)(id, SEL))objc_msgSend)((id)svcClass, sel_registerName("serviceWithDefaultShellEndpoint"));
	id opts = nil;
	if (optClass != Nil && class_getClassMethod(optClass, sel_registerName("optionsWithDictionary:")) != NULL)
		opts = ((id (*)(id, SEL, id))objc_msgSend)((id)optClass, sel_registerName("optionsWithDictionary:"), @{ @"__UnlockDevice": @YES });
	sblog("FBS %s service=%p options=%p bid=%s", tag, svc, opts, [bid UTF8String]);
	if (svc == nil)
		return;
	void (^completion)(BOOL, id) = [^(BOOL ok, id err) {
		sblog("FBS %s completion ok=%d err=%p", tag, ok, err);
		if (!ok || err != nil)
			describe_error(tag, err);
	} copy];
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
	void (^resultBlock)(id, id) = [^(id err, id result) {
		sblog("FBSSystemService %s completion err=%p result=%p", tag, err, result);
		if (err != nil)
			describe_error(tag, err);
	} copy];
	((void (*)(id, SEL, id, id, id))objc_msgSend)(svc,
	    sel_registerName("openApplication:options:withResult:"), bid, @{ @"__UnlockDevice": @YES }, resultBlock);
}

static void
try_ls_open(NSString *bid, const char *tag)
{
	Class wsClass = objc_getClass("LSApplicationWorkspace");
	if (wsClass == Nil)
		return;
	id ws = ((id (*)(id, SEL))objc_msgSend)((id)wsClass, sel_registerName("defaultWorkspace"));
	if (ws == nil)
		return;
	SEL s = sel_registerName("openApplicationWithBundleID:");
	BOOL ok = ((BOOL (*)(id, SEL, id))objc_msgSend)(ws, s, bid);
	sblog("LS %s openApplicationWithBundleID:%s -> %d", tag, [bid UTF8String], ok);
}

__attribute__((constructor)) static void
sbopen_init(void)
{
	const char *prog = getprogname() ? getprogname() : "?";
	sblog("ctor pid=%d uid=%d euid=%d prog=%s", getpid(), getuid(), geteuid(), prog);
	sblog("mainBundle id=%s", [[[NSBundle mainBundle] bundleIdentifier] UTF8String]);
	dump_methods("SBLockScreenManager");
	dump_methods("SBLockScreenViewController");
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(23 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			log_lock_state("before-swipe");
			udp_send_cmd("swipe 585 2339 645 486 600");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(25 * NSEC_PER_SEC)),
	    dispatch_get_main_queue(), ^{
		@autoreleasepool {
			try_unlock_api("after-swipe");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(37 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			log_lock_state("before-tap-camera-icon");
			udp_send_cmd("tap 649 1278");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(48 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			log_lock_state("before-camera");
			sblog("attempt-camera");
			try_fbs_open(@"com.apple.camera", "fbs-camera");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(60 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			log_lock_state("before-fbsys");
			try_fbssystem(@"com.apple.camera", "fbsys-camera");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(72 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			try_ls_open(@"com.apple.camera", "ls-camera");
		}
	});
}

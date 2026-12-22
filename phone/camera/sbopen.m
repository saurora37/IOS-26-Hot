/*
 * libsbopen.dylib: injected into the real SpringBoard (pid runs as mobile)
 * via launchd EnvironmentVariables (and/or exec inject) to unlock the lock
 * screen (via the kernel's synthetic touch UDP command server on 5141) and
 * open apps through FrontBoard / LaunchServices, logging to a file writable
 * by mobile.  The previous revision opened Camera while the lock screen was
 * still showing: the app process started (and burned CPU) but never got a
 * foreground scene, so Camera never created a capture session.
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
log_lock_state(const char *tag)
{
	Class cls = objc_getClass("SBLockScreenManager");
	if (cls == Nil) {
		sblog("LOCK %s SBLockScreenManager=nil", tag);
		return;
	}
	SEL shared = sel_registerName("sharedInstanceIfExists");
	id mgr = nil;
	if (class_respondsToSelector((id)cls, shared))
		mgr = ((id (*)(id, SEL))objc_msgSend)((id)cls, shared);
	if (mgr == nil) {
		sblog("LOCK %s mgr=nil", tag);
		return;
	}
	BOOL locked = -1;
	SEL showSel = sel_registerName("isLockScreenShowing");
	if ([mgr respondsToSelector:showSel])
		locked = ((BOOL (*)(id, SEL))objc_msgSend)(mgr, showSel);
	sblog("LOCK %s mgr=%p isLockScreenShowing=%d", tag, mgr, locked);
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
	if (optClass != Nil && class_respondsToSelector(object_getClass((id)optClass), sel_registerName("optionsWithDictionary:")))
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
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(23 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			log_lock_state("before-swipe");
			/* Same gesture as the user's successful unlock in 339e:
			 * bottom-edge swipe up on the lock screen (panel pixels). */
			udp_send_cmd("swipe 585 2339 645 486 600");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(27 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			log_lock_state("before-camera");
			sblog("attempt-camera");
			try_fbs_open(@"com.apple.camera", "fbs-camera");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(40 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			log_lock_state("before-fbsys");
			try_fbssystem(@"com.apple.camera", "fbsys-camera");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(52 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			try_ls_open(@"com.apple.camera", "ls-camera");
		}
	});
}

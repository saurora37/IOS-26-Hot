/*
 * libsbopen.dylib v7: exact replay of 339g's manual touch timeline relative
 * to SpringBoard ctor (~35s; kernel ~107s at +72s):
 *   +72.0s swipe up   451,2339 -> 532,698  300ms
 *   +74.5s swipe down 820,105  -> 876,648  300ms
 *   +77.7s longpress  895,1417 held 630ms (via zero-length 630ms swipe)
 *   +81.7s tap        649,1278 (Camera icon)
 *   +88.0s tap        649,1278 retry
 *   +102/114/126s FBS/FBSSystem/LS fallbacks.
 * Also dumps SpringBoard app/icon-launch selectors once at ctor for the next
 * fallback if the tap still does not foreground Camera.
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

static void
dump_class_sel(const char *clsname)
{
	Class cls = objc_getClass(clsname);
	if (cls == Nil) {
		sblog("SELCLASS %s=nil", clsname);
		return;
	}
	const char *keys[] = { "launch", "open", "activate", "front", "icon", "home",
	    "dismiss", "search", "bundle", "workspace", "Application", "application", "scene", "Scene", NULL };
	unsigned int n = 0;
	Method *ms = class_copyMethodList(object_getClass((id)cls), &n);
	sblog("SELCLASS %s=%p class_methods=%u", clsname, cls, n);
	int shown = 0;
	for (unsigned int i = 0; i < n && shown < 150; i++) {
		const char *nm = sel_getName(method_getName(ms[i]));
		for (int k = 0; keys[k]; k++) {
			if (strstr(nm, keys[k])) {
				sblog("SELCM %s %s", clsname, nm);
				shown++;
				break;
			}
		}
	}
	free(ms);
	n = 0;
	ms = class_copyMethodList(cls, &n);
	sblog("SELCLASS %s instance_methods=%u", clsname, n);
	shown = 0;
	for (unsigned int i = 0; i < n && shown < 300; i++) {
		const char *nm = sel_getName(method_getName(ms[i]));
		for (int k = 0; keys[k]; k++) {
			if (strstr(nm, keys[k])) {
				sblog("SELIM %s %s", clsname, nm);
				shown++;
				break;
			}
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
	void (^completion)(id, id) = [^(id response, id err) {
		sblog("FBS %s completion response=%p err=%p", tag, response, err);
		if (response == nil || err != nil)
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
	dump_class_sel("SBApplicationController");
	dump_class_sel("SBIconController");
	dump_class_sel("SBHomeScreenController");
	dump_class_sel("SBWorkspace");
	dump_class_sel("SBMainWorkspace");
	dump_class_sel("SBApplication");
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(72 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			log_lock_state("before-swipe");
			udp_send_cmd("swipe 451 2339 532 698 300");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(74.5 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			log_lock_state("before-swipe-down");
			udp_send_cmd("swipe 820 105 876 648 300");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(77.7 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			log_lock_state("before-longpress");
			udp_send_cmd("swipe 895 1417 895 1417 630");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(81.7 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			log_lock_state("before-tap-camera-icon");
			udp_send_cmd("tap 649 1278");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(88 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			log_lock_state("before-tap-retry");
			udp_send_cmd("tap 649 1278");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(102 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			log_lock_state("before-camera");
			sblog("attempt-camera");
			try_fbs_open(@"com.apple.camera", "fbs-camera");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(114 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			log_lock_state("before-fbsys");
			try_fbssystem(@"com.apple.camera", "fbsys-camera");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(126 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			try_ls_open(@"com.apple.camera", "ls-camera");
		}
	});
}

/*
 * libsbopen.dylib v8 (compact):
 *   +72.0s swipe up   451,2339 -> 532,698  300ms (unlock)
 *   +74.5s swipe down 820,105  -> 876,648  300ms
 *   +77.7s longpress  895,1417 held 630ms
 *   +81.7s tap        649,1278 (Camera icon)
 *   +83s   dump UIViewController tree
 *   +86s   call SBHomeScreenController dismissSearchView if present
 *   +88s   try SBApplicationController.cameraApplication -> launchFromIcon
 *   +91s   dump UI tree again
 *   +102s  FBS openApplication fallback
 * Runtime introspection only; no unlock API.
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
	} @catch (id e) {
		sblog("%s error introspection failed", tag);
	}
}

static id
lock_manager(void)
{
	Class cls = objc_getClass("SBLockScreenManager");
	if (cls == Nil)
		return nil;
	const char *names[] = { "sharedInstance", "sharedInstanceIfExists", "sharedManager", NULL };
	for (int i = 0; names[i]; i++) {
		SEL sel = sel_registerName(names[i]);
		if (class_getClassMethod(cls, sel) != NULL) {
			id mgr = ((id (*)(id, SEL))objc_msgSend)((id)cls, sel);
			if (mgr != nil)
				return mgr;
		}
	}
	return nil;
}

static void
log_lock_state(const char *tag)
{
	id mgr = lock_manager();
	if (mgr == nil) {
		sblog("LOCK %s mgr=nil", tag);
		return;
	}
	int showing = -2, uilocked = -2;
	SEL s1 = sel_registerName("isLockScreenShowing"), s2 = sel_registerName("isUILocked");
	if ([mgr respondsToSelector:s1])
		showing = ((BOOL (*)(id, SEL))objc_msgSend)(mgr, s1) ? 1 : 0;
	if ([mgr respondsToSelector:s2])
		uilocked = ((BOOL (*)(id, SEL))objc_msgSend)(mgr, s2) ? 1 : 0;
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

static id
sb_msg0(id obj, const char *selname)
{
	if (obj == nil)
		return nil;
	SEL s = sel_registerName(selname);
	if (![obj respondsToSelector:s])
		return nil;
	return ((id (*)(id, SEL))objc_msgSend)(obj, s);
}

static id
sb_shared_from(const char *clsname, const char *n1, const char *n2)
{
	Class c = objc_getClass(clsname);
	if (c == Nil)
		return nil;
	const char *names[] = { n1, n2, NULL };
	for (int i = 0; names[i]; i++) {
		SEL s = sel_registerName(names[i]);
		if (class_getClassMethod(c, s) != NULL) {
			id r = ((id (*)(id, SEL))objc_msgSend)((id)c, s);
			sblog("SB %s %s -> %p", clsname, names[i], r);
			if (r != nil)
				return r;
		} else {
			sblog("SB %s no class method %s", clsname, names[i]);
		}
	}
	return nil;
}

static void
walk_vc(id vc, int depth, int *count, int do_dismiss)
{
	if (vc == nil || depth > 6 || *count > 80)
		return;
	(*count)++;
	const char *cn = class_getName(object_getClass(vc));
	sblog("VC d=%d %s ptr=%p", depth, cn, vc);
	SEL ds = sel_registerName("dismissSearchView");
	if ([vc respondsToSelector:ds]) {
		sblog("VC %s responds dismissSearchView do=%d", cn, do_dismiss);
		if (do_dismiss) {
			@try {
				((void (*)(id, SEL))objc_msgSend)(vc, ds);
				sblog("VC dismissSearchView called on %s", cn);
			} @catch (id e) {
				sblog("VC dismissSearchView EXC %s", [[e description] UTF8String]);
			}
		}
	}
	id p = sb_msg0(vc, "presentedViewController");
	if (p != nil)
		walk_vc(p, depth + 1, count, do_dismiss);
	id kids = sb_msg0(vc, "childViewControllers");
	if ([kids isKindOfClass:[NSArray class]]) {
		for (id k in kids)
			walk_vc(k, depth + 1, count, do_dismiss);
	}
}

static void
log_ui_tree(const char *tag, int do_dismiss)
{
	@try {
		Class uiCls = objc_getClass("UIApplication");
		id app = uiCls ? ((id (*)(id, SEL))objc_msgSend)((id)uiCls, sel_registerName("sharedApplication")) : nil;
		id key = sb_msg0(app, "keyWindow");
		sblog("UITREE %s app=%p key=%p keyClass=%s keyRoot=%p", tag, app, key,
		    key ? class_getName(object_getClass(key)) : "nil", sb_msg0(key, "rootViewController"));
		id wins = sb_msg0(app, "windows");
		if ([wins isKindOfClass:[NSArray class]]) {
			int idx = 0;
			for (id w in wins) {
				id root = sb_msg0(w, "rootViewController");
				sblog("UITREE %s win[%d] class=%s root=%p rootClass=%s", tag, idx,
				    class_getName(object_getClass(w)), root,
				    root ? class_getName(object_getClass(root)) : "nil");
				int count = 0;
				walk_vc(root, 0, &count, do_dismiss);
				idx++;
				if (idx >= 10)
					break;
			}
		} else {
			int count = 0;
			walk_vc(sb_msg0(key, "rootViewController"), 0, &count, do_dismiss);
		}
	} @catch (id e) {
		sblog("UITREE %s EXC %s", tag, [[e description] UTF8String]);
	}
}

static void
try_sb_launch_camera(const char *tag)
{
	@try {
		id iconCtrl = sb_shared_from("SBIconController", "sharedInstance", "sharedInstanceIfExists");
		id ctrl = sb_shared_from("SBApplicationController", "sharedInstance", "sharedInstanceIfExists");
		if (ctrl == nil && iconCtrl != nil)
			ctrl = sb_msg0(iconCtrl, "applicationController");
		id cam = ctrl ? sb_msg0(ctrl, "cameraApplication") : nil;
		sblog("SBLAUNCH %s ctrl=%p iconCtrl=%p cam=%p camClass=%s", tag, ctrl, iconCtrl, cam,
		    cam ? class_getName(object_getClass(cam)) : "nil");
		if (cam == nil)
			return;
		int front = -2, running = -2;
		SEL sf = sel_registerName("isFrontmost"), sr = sel_registerName("isRunning");
		if ([cam respondsToSelector:sf])
			front = ((BOOL (*)(id, SEL))objc_msgSend)(cam, sf) ? 1 : 0;
		if ([cam respondsToSelector:sr])
			running = ((BOOL (*)(id, SEL))objc_msgSend)(cam, sr) ? 1 : 0;
		sblog("SBLAUNCH %s cam isFrontmost=%d isRunning=%d", tag, front, running);
		id icon = nil;
		if (iconCtrl != nil) {
			id model = sb_msg0(iconCtrl, "iconModel");
			sblog("SBLAUNCH %s iconModel=%p class=%s", tag, model,
			    model ? class_getName(object_getClass(model)) : "nil");
			if (model != nil) {
				const char *sels[] = { "applicationIconForBundleIdentifier:createIfNeeded:",
				    "applicationIconForBundleIdentifier:", "leafIconForIdentifier:",
				    "iconWithIdentifier:", NULL };
				for (int k = 0; sels[k]; k++) {
					SEL s = sel_registerName(sels[k]);
					if (![model respondsToSelector:s]) {
						sblog("SBLAUNCH %s model no %s", tag, sels[k]);
						continue;
					}
					if (strstr(sels[k], "createIfNeeded"))
						icon = ((id (*)(id, SEL, id, BOOL))objc_msgSend)(model, s,
						    @"com.apple.camera", NO);
					else
						icon = ((id (*)(id, SEL, id))objc_msgSend)(model, s,
						    @"com.apple.camera");
					sblog("SBLAUNCH %s icon lookup %s -> %p class=%s", tag, sels[k], icon,
					    icon ? class_getName(object_getClass(icon)) : "nil");
					if (icon != nil)
						break;
				}
			}
		}
		SEL lf = sel_registerName("launchFromIcon:location:context:");
		Method m = class_getInstanceMethod(object_getClass(cam), lf);
		sblog("SBLAUNCH %s method launchFromIcon=%p types=%s", tag, m,
		    m ? method_getTypeEncoding(m) : "none");
		BOOL ok = NO;
		if (m != NULL) {
			@try {
				ok = ((BOOL (*)(id, SEL, id, long, id))objc_msgSend)(cam, lf, icon, (long)0, nil);
			} @catch (id e) {
				sblog("SBLAUNCH launchFromIcon EXC %s", [[e description] UTF8String]);
			}
		}
		sblog("SBLAUNCH %s launchFromIcon ok=%d", tag, ok);
		if (!ok) {
			SEL lf2 = sel_registerName("icon:launchFromLocation:context:");
			Method m2 = class_getInstanceMethod(object_getClass(cam), lf2);
			sblog("SBLAUNCH %s method icon:launchFromLocation=%p types=%s", tag, m2,
			    m2 ? method_getTypeEncoding(m2) : "none");
			if (m2 != NULL) {
				@try {
					ok = ((BOOL (*)(id, SEL, id, long, id))objc_msgSend)(cam, lf2, icon, (long)0, nil);
				} @catch (id e) {
					sblog("SBLAUNCH icon:launchFromLocation EXC %s", [[e description] UTF8String]);
				}
			}
			sblog("SBLAUNCH %s icon:launchFromLocation ok=%d", tag, ok);
		}
	} @catch (id e) {
		sblog("SBLAUNCH %s EXC %s", tag, [[e description] UTF8String]);
	}
}

__attribute__((constructor)) static void
sbopen_init(void)
{
	const char *prog = getprogname() ? getprogname() : "?";
	sblog("ctor pid=%d uid=%d euid=%d prog=%s", getpid(), getuid(), geteuid(), prog);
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
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(83 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			log_ui_tree("after-tap", 0);
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(86 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			log_lock_state("before-sblaunch");
			log_ui_tree("dismiss-search", 1);
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(88 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			try_sb_launch_camera("after-gestures");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(91 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			log_ui_tree("after-sblaunch", 0);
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
}

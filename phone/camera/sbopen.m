/*
 * libsbopen.dylib v12:
 *  - +160s: unlock swipe 451,2339 -> 532,698 (proven isUILocked=0 in 342d/342e)
 *  - +166s (main queue): SBApplicationController.cameraApplication ->
 *    launchFromIcon:location:context: with the Camera icon from SBIconModel
 *    (normal SpringBoard launch, no control-center movie shortcut)
 *  - +171s: retry launch if still not running
 *  - +178s: report isRunning/isFrontmost
 * All UIKit/SpringBoard work runs on the main queue (v8's off-main UIKit
 * calls crashed SpringBoard).
 */
#import <Foundation/Foundation.h>
#import <objc/runtime.h>
#import <objc/message.h>
#import <dispatch/dispatch.h>
#import <fcntl.h>
#import <stdarg.h>
#import <stdio.h>
#import <string.h>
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
			if (r != nil)
				return r;
		}
	}
	return nil;
}

static void
dump_sels(const char *clsname, const char *filter)
{
	Class c = objc_getClass(clsname);
	if (c == Nil) {
		sblog("SELS %s not found", clsname);
		return;
	}
	unsigned int n = 0;
	Method *list = class_copyMethodList(c, &n);
	int shown = 0;
	for (unsigned int i = 0; i < n && shown < 80; i++) {
		const char *nm = sel_getName(method_getName(list[i]));
		if (filter == NULL || strstr(nm, filter) != NULL) {
			sblog("SELS %s %s", clsname, nm);
			shown++;
		}
	}
	if (list != NULL)
		free(list);
	sblog("SELS %s total=%u shown=%d", clsname, n, shown);
}

static void
log_lock_state(const char *tag)
{
	id mgr = sb_shared_from("SBLockScreenManager", "sharedInstance", "sharedInstanceIfExists");
	int uilocked = -2;
	if (mgr != nil) {
		SEL s2 = sel_registerName("isUILocked");
		if ([mgr respondsToSelector:s2])
			uilocked = ((BOOL (*)(id, SEL))objc_msgSend)(mgr, s2) ? 1 : 0;
	}
	sblog("LOCK %s mgr=%p isUILocked=%d", tag, mgr, uilocked);
}

static int
camera_running(void)
{
	id ctrl = sb_shared_from("SBApplicationController", "sharedInstance", "sharedInstanceIfExists");
	id cam = ctrl ? sb_msg0(ctrl, "cameraApplication") : nil;
	int running = -2, front = -2;
	if (cam != nil) {
		SEL sr = sel_registerName("isRunning"), sf = sel_registerName("isFrontmost");
		if ([cam respondsToSelector:sr])
			running = ((BOOL (*)(id, SEL))objc_msgSend)(cam, sr) ? 1 : 0;
		if ([cam respondsToSelector:sf])
			front = ((BOOL (*)(id, SEL))objc_msgSend)(cam, sf) ? 1 : 0;
	}
	sblog("CHECK cam=%p running=%d frontmost=%d", cam, running, front);
	return running;
}

static int
udp_send_cmd(const char *cmd)
{
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0)
		return -1;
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
try_launch_on_main(const char *tag)
{
	@try {
		@autoreleasepool {
			log_lock_state(tag);
			int running = camera_running();
			if (running == 1) {
				sblog("LAUNCH %s camera already running -> no launch", tag);
				return;
			}
			id ctrl = sb_shared_from("SBApplicationController", "sharedInstance", "sharedInstanceIfExists");
			id cam = ctrl ? sb_msg0(ctrl, "cameraApplication") : nil;
			id iconCtrl = sb_shared_from("SBIconController", "sharedInstance", "sharedInstanceIfExists");
			id model = iconCtrl ? sb_msg0(iconCtrl, "iconModel") : nil;
			sblog("LAUNCH %s ctrl=%p cam=%p iconCtrl=%p model=%p", tag, ctrl, cam, iconCtrl, model);
			id icon = nil;
			if (model != nil) {
				const char *sels[] = {
					"applicationIconForBundleIdentifier:createIfNeeded:",
					"applicationIconForBundleIdentifier:",
					"leafIconForIdentifier:",
					"iconWithIdentifier:",
					NULL
				};
				for (int k = 0; sels[k]; k++) {
					SEL s = sel_registerName(sels[k]);
					if (![model respondsToSelector:s])
						continue;
					if (strstr(sels[k], "createIfNeeded"))
						icon = ((id (*)(id, SEL, id, BOOL))objc_msgSend)(model, s, @"com.apple.camera", YES);
					else
						icon = ((id (*)(id, SEL, id))objc_msgSend)(model, s, @"com.apple.camera");
					sblog("LAUNCH %s lookup %s -> %p class=%s", tag, sels[k], icon,
					    icon ? class_getName(object_getClass(icon)) : "nil");
					if (icon != nil)
						break;
				}
			}
			if (cam == nil) {
				sblog("LAUNCH %s no cameraApplication", tag);
				return;
			}
			BOOL ok = NO;
			SEL s1 = sel_registerName("launchFromIcon:location:context:");
			if ([cam respondsToSelector:s1]) {
				@try {
					ok = ((BOOL (*)(id, SEL, id, long, id))objc_msgSend)(cam, s1, icon, (long)0, nil);
				} @catch (id e) {
					sblog("LAUNCH %s launchFromIcon EXC %s", tag, [[e description] UTF8String]);
				}
				sblog("LAUNCH %s launchFromIcon icon=%p ok=%d", tag, icon, ok);
			} else {
				sblog("LAUNCH %s no launchFromIcon selector", tag);
			}
			if (!ok) {
				SEL s2 = sel_registerName("icon:launchFromLocation:context:");
				if ([cam respondsToSelector:s2]) {
					@try {
						ok = ((BOOL (*)(id, SEL, id, long, id))objc_msgSend)(cam, s2, icon, (long)0, nil);
					} @catch (id e) {
						sblog("LAUNCH %s icon:launchFromLocation EXC %s", tag, [[e description] UTF8String]);
					}
					sblog("LAUNCH %s icon:launchFromLocation ok=%d", tag, ok);
				}
			}
		}
	} @catch (id e) {
		sblog("LAUNCH %s outer EXC %s", tag, [[e description] UTF8String]);
	}
}

static void
on_main(const char *tag, void (^blk)(void))
{
	dispatch_async(dispatch_get_main_queue(), ^{
		@try {
			@autoreleasepool {
				sblog("MAIN enter %s", tag);
				blk();
				sblog("MAIN exit %s", tag);
			}
		} @catch (id e) {
			sblog("MAIN %s EXC %s", tag, [[e description] UTF8String]);
		}
	});
}

__attribute__((constructor)) static void
sbopen_init(void)
{
	const char *prog = getprogname() ? getprogname() : "?";
	sblog("ctor v12 pid=%d uid=%d prog=%s", getpid(), getuid(), prog);

	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(160 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			log_lock_state("before-swipe");
			udp_send_cmd("swipe 451 2339 532 698 300");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(166 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		on_main("t166", ^{
			dump_sels("SBIconModel", "Icon");
			dump_sels("SBIconModel", "icon");
			dump_sels("SBIconController", "launch");
			try_launch_on_main("t166");
		});
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(171 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		on_main("t171", ^{
			try_launch_on_main("t171");
		});
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(178 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		on_main("t178", ^{
			log_lock_state("t178");
			camera_running();
		});
	});
}

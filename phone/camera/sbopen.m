/*
 * libsbopen.dylib v9:
 * 339s showed that the 339g synthetic sequence fails in the first ~100s of
 * boot (SpringBoard main thread busy/stalled) but succeeds when replayed at
 * system uptime ~194s (PID 362 round): longpress 895,1417 started camera
 * prewarm and tap 649,1278 ran Camera, which then opened a capture graph.
 * v9 therefore does NOT call dismissSearchView / UI APIs (off-main UIKit
 * calls crashed SpringBoard) and replays the exact 339g gesture timeline at
 * SpringBoard ctor +160s (kernel uptime ~195s):
 *   +160.0s swipe up   451,2339 -> 532,698  300ms
 *   +162.5s swipe down 820,105  -> 876,648  300ms
 *   +165.7s longpress  895,1417 held 630ms
 *   +169.7s tap        649,1278 (Camera)
 *   +176s / +184s main-queue camera isRunning check; retry tap if not running.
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

static void
log_lock_state(const char *tag)
{
	Class cls = objc_getClass("SBLockScreenManager");
	id mgr = nil;
	if (cls != Nil) {
		const char *names[] = { "sharedInstance", "sharedInstanceIfExists", NULL };
		for (int i = 0; names[i]; i++) {
			SEL s = sel_registerName(names[i]);
			if (class_getClassMethod(cls, s) != NULL) {
				mgr = ((id (*)(id, SEL))objc_msgSend)((id)cls, s);
				if (mgr != nil)
					break;
			}
		}
	}
	int uilocked = -2;
	if (mgr != nil) {
		SEL s2 = sel_registerName("isUILocked");
		if ([mgr respondsToSelector:s2])
			uilocked = ((BOOL (*)(id, SEL))objc_msgSend)(mgr, s2) ? 1 : 0;
	}
	sblog("LOCK %s mgr=%p isUILocked=%d", tag, mgr, uilocked);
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

static int
camera_running(void)
{
	id ctrl = nil;
	Class cls = objc_getClass("SBApplicationController");
	if (cls != Nil) {
		const char *names[] = { "sharedInstance", "sharedInstanceIfExists", NULL };
		for (int i = 0; names[i]; i++) {
			SEL s = sel_registerName(names[i]);
			if (class_getClassMethod(cls, s) != NULL) {
				ctrl = ((id (*)(id, SEL))objc_msgSend)((id)cls, s);
				if (ctrl != nil)
					break;
			}
		}
	}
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

static void
check_or_retry(const char *tag)
{
	dispatch_async(dispatch_get_main_queue(), ^{
		@try {
			@autoreleasepool {
				int r = camera_running();
				if (r != 1) {
					sblog("CHECK %s not running -> retry tap 649,1278", tag);
					udp_send_cmd("tap 649 1278");
				}
			}
		} @catch (id e) {
			sblog("CHECK %s EXC %s", tag, [[e description] UTF8String]);
		}
	});
}

__attribute__((constructor)) static void
sbopen_init(void)
{
	const char *prog = getprogname() ? getprogname() : "?";
	sblog("ctor pid=%d uid=%d prog=%s", getpid(), getuid(), prog);
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(160 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			log_lock_state("before-swipe");
			udp_send_cmd("swipe 451 2339 532 698 300");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(162.5 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			log_lock_state("before-swipe-down");
			udp_send_cmd("swipe 820 105 876 648 300");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(165.7 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			log_lock_state("before-longpress");
			udp_send_cmd("swipe 895 1417 895 1417 630");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(169.7 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			log_lock_state("before-tap-camera");
			udp_send_cmd("tap 649 1278");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(176 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		check_or_retry("t176");
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(184 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		dispatch_async(dispatch_get_main_queue(), ^{
			@try {
				@autoreleasepool {
					camera_running();
				}
			} @catch (id e) {
			}
		});
	});
}
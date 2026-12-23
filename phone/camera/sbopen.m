/*
 * libsbopen.dylib v18: unlock; open CC; longpress camera tile; dump CC tree;
 * try LSApplicationWorkspace openApplicationWithBundleID and UIApplication openURL camera://
 */
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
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

static int g_cc_count;

static void
walk_cc(UIView *v, int depth, int is_cc)
{
	if (v == nil || depth > 16 || g_cc_count > 1500)
		return;
	BOOL ctl = [v isKindOfClass:[UIControl class]];
	NSString *cn = NSStringFromClass([v class]);
	NSString *label = v.accessibilityLabel ?: @"";
	NSString *ident = v.accessibilityIdentifier ?: @"";
	NSString *val = v.accessibilityValue ?: @"";
	const char *cn_s = [cn UTF8String] ?: "?";
	const char *lb_s = [label UTF8String] ?: "";
	const char *id_s = [ident UTF8String] ?: "";
	const char *val_s = [val UTF8String] ?: "";
	BOOL camish = (lb_s[0] != 0) || (id_s[0] != 0) || ctl;
	if (is_cc || camish) {
		g_cc_count++;
		CGRect f = [v convertRect:v.bounds toView:nil];
		sblog("CC d=%d %s f=%.1f,%.1f %.1fx%.1f hid=%d a=%.2f en=%d ctl=%d lbl='%s' id='%s' val='%s'",
		    depth, cn_s, f.origin.x, f.origin.y, f.size.width, f.size.height,
		    v.hidden ? 1 : 0, (double)v.alpha, v.userInteractionEnabled ? 1 : 0, ctl ? 1 : 0,
		    lb_s, id_s, val_s);
	}
	for (UIView *sub in v.subviews)
		walk_cc(sub, depth + 1, is_cc);
}

static void
dump_cc_ui(void)
{
	@try {
		@autoreleasepool {
			UIApplication *app = [UIApplication sharedApplication];
			NSArray *wins = app.windows;
			sblog("UI windows=%lu", (unsigned long)[wins count]);
			for (UIWindow *w in wins) {
				NSString *wc = NSStringFromClass([w class]) ?: @"?";
				BOOL is_cc = [wc containsString:@"ControlCenter"];
				CGRect f = w.frame;
				sblog("WIN %s f=%.0f,%.0f %.0fx%.0f level=%.1f hid=%d root=%s", [wc UTF8String],
				    f.origin.x, f.origin.y, f.size.width, f.size.height, (double)w.windowLevel,
				    w.hidden ? 1 : 0, [NSStringFromClass([w.rootViewController class]) UTF8String] ?: "nil");
				walk_cc(w, 0, is_cc ? 1 : 0);
			}
			sblog("UI cc_count=%d", g_cc_count);
		}
	} @catch (id e) {
		sblog("UI dump EXC %s", [[e description] UTF8String]);
	}
}

static void
try_launch_camera(void)
{
	Class wscls = objc_getClass("LSApplicationWorkspace");
	sblog("LAUNCH LSApplicationWorkspace=%p", wscls);
	if (wscls != Nil) {
		id ws = sb_shared_from("LSApplicationWorkspace", "defaultWorkspace", "sharedInstance");
		sblog("LAUNCH defaultWorkspace=%p", ws);
		if (ws != nil) {
			SEL s = sel_registerName("openApplicationWithBundleID:");
			if ([ws respondsToSelector:s]) {
				BOOL ok = ((BOOL (*)(id, SEL, id))objc_msgSend)(ws, s, @"com.apple.camera");
				sblog("LAUNCH openApplicationWithBundleID ok=%d", ok ? 1 : 0);
			} else {
				sblog("LAUNCH no openApplicationWithBundleID: selector");
			}
			SEL s2 = sel_registerName("openSensitiveURL:withOptions:");
			if ([ws respondsToSelector:s2]) {
				BOOL ok2 = ((BOOL (*)(id, SEL, id, id))objc_msgSend)(ws, s2,
				    [NSURL URLWithString:@"camera://"], nil);
				sblog("LAUNCH openSensitiveURL camera:// ok=%d", ok2 ? 1 : 0);
			}
		}
	}
	UIApplication *app = [UIApplication sharedApplication];
	SEL ou = sel_registerName("openURL:");
	if ([app respondsToSelector:ou]) {
		BOOL ok3 = ((BOOL (*)(id, SEL, id))objc_msgSend)(app, ou, [NSURL URLWithString:@"camera://"]);
		sblog("LAUNCH UIApplication openURL ok=%d", ok3 ? 1 : 0);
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
	sblog("ctor v18 pid=%d uid=%d prog=%s", getpid(), getuid(), prog);

	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(150 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			log_lock_state("t150");
			udp_send_cmd("swipe 451 2339 532 698 300");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(156 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			log_lock_state("t156-before-cc");
			udp_send_cmd("swipe 820 105 876 648 300");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(159 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			sblog("CC longpress camera tile");
			udp_send_cmd("swipe 895 1417 895 1417 630");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(162 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		on_main("t162-ccdump", ^{
			dump_cc_ui();
			try_launch_camera();
		});
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(180 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		on_main("t180", ^{
			log_lock_state("t180");
		});
	});
}

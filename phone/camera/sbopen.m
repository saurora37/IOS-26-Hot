/*
 * libsbopen.dylib v14:
 *  - +150s (main queue): dump lock-screen UIWindow/UIView tree (frames,
 *    class, accessibility label/identifier), and if a UIControl whose
 *    class/label/identifier mentions camera/flash is found, send touchDown+up.
 *  - +160s: unlock swipe 451,2339 -> 532,698
 *  - +178s: report lock/running state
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

static UIControl *g_cam_ctl;
static int g_ui_count;

static void
walk_view(UIView *v, int depth)
{
	if (v == nil || depth > 16 || g_ui_count > 700)
		return;
	g_ui_count++;
	NSString *cn = NSStringFromClass([v class]);
	NSString *label = v.accessibilityLabel ?: @"";
	NSString *ident = v.accessibilityIdentifier ?: @"";
	const char *cn_s = [cn UTF8String] ?: "?";
	const char *lb_s = [label UTF8String] ?: "";
	const char *id_s = [ident UTF8String] ?: "";
	NSString *lbl_l = [label lowercaseString];
	NSString *cls_l = [cn lowercaseString];
	NSString *id_l = [ident lowercaseString];
	BOOL ctl = [v isKindOfClass:[UIControl class]];
	BOOL camish = [lbl_l containsString:@"camera"] || [lbl_l containsString:@"相机"] ||
	    [id_l containsString:@"camera"] || [cls_l containsString:@"camera"] ||
	    [cls_l containsString:@"flash"] || [cls_l containsString:@"grabber"] ||
	    [cls_l containsString:@"shortcut"];
	if (ctl || camish || depth <= 2) {
		CGRect f = [v convertRect:v.bounds toView:nil];
		sblog("UI d=%d %s f=%.0f,%.0f %.0fx%.0f hid=%d a=%.2f en=%d ctl=%d lbl='%s' id='%s'",
		    depth, cn_s, f.origin.x, f.origin.y, f.size.width, f.size.height,
		    v.hidden ? 1 : 0, (double)v.alpha, v.userInteractionEnabled ? 1 : 0, ctl ? 1 : 0,
		    lb_s, id_s);
		if (ctl && camish && g_cam_ctl == nil)
			g_cam_ctl = (UIControl *)v;
	}
	for (UIView *sub in v.subviews)
		walk_view(sub, depth + 1);
}

static void
dump_lock_ui(void)
{
	@try {
		@autoreleasepool {
			UIApplication *app = [UIApplication sharedApplication];
			NSArray *wins = app.windows;
			sblog("UI windows=%lu", (unsigned long)[wins count]);
			for (UIWindow *w in wins) {
				CGRect f = w.frame;
				sblog("WIN %s f=%.0f,%.0f %.0fx%.0f level=%.1f hid=%d root=%s", [NSStringFromClass([w class]) UTF8String] ?: "?",
				    f.origin.x, f.origin.y, f.size.width, f.size.height, (double)w.windowLevel,
				    w.hidden ? 1 : 0, [NSStringFromClass([w.rootViewController class]) UTF8String] ?: "nil");
				walk_view(w, 0);
			}
			sblog("UI found camera ctl=%p", g_cam_ctl);
			if (g_cam_ctl != nil) {
				[g_cam_ctl sendActionsForControlEvents:UIControlEventTouchDown];
				[g_cam_ctl sendActionsForControlEvents:UIControlEventTouchUpInside];
				sblog("UI sent touchDown+up to camera ctl");
			}
		}
	} @catch (id e) {
		sblog("UI dump EXC %s", [[e description] UTF8String]);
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
	sblog("ctor v14 pid=%d uid=%d prog=%s", getpid(), getuid(), prog);

	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(150 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		on_main("t150-uidump", ^{
			log_lock_state("t150");
			dump_lock_ui();
		});
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(160 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			log_lock_state("before-swipe");
			udp_send_cmd("swipe 451 2339 532 698 300");
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(178 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		on_main("t178", ^{
			log_lock_state("t178");
		});
	});
}

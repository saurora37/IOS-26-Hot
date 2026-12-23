/* v23: unlock, open Control Center, scan visible CC Camera tile, real tap with 2.88 panel scale */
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

static void sblog(const char *fmt, ...) {
    va_list ap; char buf[1024];
    va_start(ap, fmt); vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap);
    int fd = open("/private/var/local/sbopen_sb.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd >= 0) { dprintf(fd, "sbopen[%d]: %s\n", getpid(), buf); fsync(fd); close(fd); }
}
static id sb_shared_from(const char *clsname, const char *n1, const char *n2) {
    Class c = objc_getClass(clsname); if (c == Nil) return nil;
    const char *names[] = { n1, n2, NULL };
    for (int i = 0; names[i]; i++) {
        SEL s = sel_registerName(names[i]);
        if (class_getClassMethod(c, s) != NULL) {
            id r = ((id (*)(id, SEL))objc_msgSend)((id)c, s);
            if (r != nil) return r;
        }
    }
    return nil;
}
static int is_locked(void) {
    id mgr = sb_shared_from("SBLockScreenManager", "sharedInstance", "sharedInstanceIfExists");
    if (mgr != nil) {
        SEL s2 = sel_registerName("isUILocked");
        if ([mgr respondsToSelector:s2]) return ((BOOL (*)(id, SEL))objc_msgSend)(mgr, s2) ? 1 : 0;
    }
    return -2;
}
static int udp_send_cmd(const char *cmd) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0); if (fd < 0) return -1;
    struct sockaddr_in dst; memset(&dst, 0, sizeof(dst));
    dst.sin_len = sizeof(dst); dst.sin_family = AF_INET; dst.sin_port = htons(5141); dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ssize_t n = sendto(fd, cmd, strlen(cmd), 0, (struct sockaddr *)&dst, sizeof(dst));
    int err = errno; close(fd);
    sblog("UDP '%s' -> %zd errno=%d", cmd, n, err);
    return (int)n;
}
static NSString *icon_str(id icon, const char *selname) {
    if (icon == nil) return nil;
    SEL s = sel_registerName(selname);
    if (![icon respondsToSelector:s]) return nil;
    id v = ((id (*)(id, SEL))objc_msgSend)(icon, s);
    if ([v isKindOfClass:[NSString class]]) return (NSString *)v;
    if (v != nil) return [v description];
    return nil;
}
static int g_nodes;
static const CGFloat kPanelScale = 2.88;
static void scan_icons(UIView *v, int depth, int *found) {
    if (v == nil || depth > 26 || g_nodes > 3000 || *found) return;
    g_nodes++;
    if ([v isKindOfClass:objc_getClass("SBIconView")]) {
        id icon = nil;
        @try { icon = [v valueForKey:@"icon"]; } @catch (id e) {}
        NSString *dn = icon_str(icon, "displayName");
        NSString *ident = icon_str(icon, "uniqueIdentifier");
        CGRect f = [v convertRect:v.bounds toView:nil];
        if (dn && [dn rangeOfString:@"Camera" options:NSCaseInsensitiveSearch].location != NSNotFound) {
            CGFloat cxp = f.origin.x + f.size.width * 0.5;
            CGFloat cyp = f.origin.y + f.size.height * 0.5;
            CGFloat cx = cxp * kPanelScale;
            CGFloat cy = cyp * kPanelScale;
            char cmd[64];
            snprintf(cmd, sizeof(cmd), "tap %.0f %.0f", cx, cy);
            sblog("CAMTILE f=%.1f,%.1f %.1fx%.1f dn='%s' id='%s' center pt=(%.1f,%.1f) px=(%.0f,%.0f)", f.origin.x, f.origin.y, f.size.width, f.size.height, [dn UTF8String], ident ? [ident UTF8String] : "", cxp, cyp, cx, cy);
            udp_send_cmd(cmd);
            *found = 1;
            return;
        }
    }
    NSArray *subs = [v subviews];
    for (UIView *s in subs) {
        scan_icons(s, depth + 1, found);
        if (*found) return;
    }
}
static void tap_cc_camera(void) {
    @try {
        @autoreleasepool {
            UIApplication *app = [UIApplication sharedApplication];
            sblog("CCTAP begin windows=%lu locked=%d", (unsigned long)[app.windows count], is_locked());
            int found = 0;
            for (UIWindow *w in app.windows) {
                NSString *wc = NSStringFromClass([w class]);
                if (w.hidden || ![wc containsString:@"ControlCenter"]) continue;
                sblog("CCTAP CC window %s f=%.0f,%.0f %.0fx%.0f", [wc UTF8String] ?: "?", w.frame.origin.x, w.frame.origin.y, w.frame.size.width, w.frame.size.height);
                scan_icons(w, 0, &found);
                if (found) break;
            }
            sblog("CCTAP CC result found=%d nodes=%d", found, g_nodes);
            if (!found) {
                for (UIWindow *w in app.windows) {
                    if (w.hidden) continue;
                    scan_icons(w, 0, &found);
                    if (found) break;
                }
                sblog("CCTAP all result found=%d nodes=%d", found, g_nodes);
            }
        }
    } @catch (id e) {
        sblog("CCTAP EXC %s", [[e description] UTF8String]);
    }
}
static void dump_wins(void) {
    @try {
        @autoreleasepool {
            UIApplication *app = [UIApplication sharedApplication];
            NSArray *wins = app.windows;
            sblog("WINS n=%lu state=%ld", (unsigned long)[wins count], (long)app.applicationState);
            for (UIWindow *w in wins) {
                CGRect f = w.frame;
                sblog("W %s f=%.0f,%.0f %.0fx%.0f hid=%d", [NSStringFromClass([w class]) UTF8String] ?: "?", f.origin.x, f.origin.y, f.size.width, f.size.height, w.hidden ? 1 : 0);
            }
        }
    } @catch (id e) {
        sblog("WINS EXC %s", [[e description] UTF8String]);
    }
}
static void on_main(const char *tag, void (^blk)(void)) {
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
__attribute__((constructor)) static void sbopen_init(void) {
    const char *prog = getprogname() ? getprogname() : "?";
    sblog("ctor v23 pid=%d uid=%d prog=%s", getpid(), getuid(), prog);
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(150 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        on_main("t150-unlock", ^{
            sblog("LOCK t150=%d", is_locked());
            udp_send_cmd("swipe 451 2339 532 698 300");
        });
    });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(154 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        on_main("t154", ^{
            int lk = is_locked();
            sblog("LOCK t154=%d", lk);
            if (lk != 0) udp_send_cmd("swipe 540 2200 540 650 350");
        });
    });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(158 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        on_main("t158-open-cc", ^{
            sblog("LOCK t158=%d", is_locked());
            if (is_locked() == 0) udp_send_cmd("swipe 820 105 876 648 300");
        });
    });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(162 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        on_main("t162-tap-camera-tile", ^{
            sblog("LOCK t162=%d", is_locked());
            tap_cc_camera();
        });
    });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(166 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        on_main("t166-retry-tile", ^{
            sblog("LOCK t166=%d", is_locked());
            tap_cc_camera();
        });
    });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(200 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        on_main("t200", ^{
            sblog("LOCK t200=%d", is_locked());
            dump_wins();
        });
    });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(240 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        on_main("t240", ^{
            sblog("LOCK t240=%d", is_locked());
        });
    });
}

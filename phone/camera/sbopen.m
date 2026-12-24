/* v25: SpringBoard opens Camera.app via LaunchServices (default Photo/back), injected Camera dylib
 * dumps its own view hierarchy and taps the flip button twice to exercise rear->front->rear switching. */
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#import <AudioToolbox/AudioToolbox.h>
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
static int open_camera_app(void) {
    Class wsClass = objc_getClass("LSApplicationWorkspace");
    if (wsClass == Nil) return -1;
    id ws = ((id (*)(id, SEL))objc_msgSend)((id)wsClass, sel_registerName("defaultWorkspace"));
    if (ws == nil) return -2;
    BOOL ok = ((BOOL (*)(id, SEL, id))objc_msgSend)(ws, sel_registerName("openApplicationWithBundleID:"), @"com.apple.camera");
    sblog("OPENAPP LSApplicationWorkspace -> %d", ok ? 1 : 0);
    if (ok) return 1;
    Class fbClass = objc_getClass("FBSSystemService");
    if (fbClass != Nil) {
        id svc = ((id (*)(id, SEL))objc_msgSend)((id)fbClass, sel_registerName("sharedService"));
        if (svc != nil) {
            ((void (*)(id, SEL, id, id, id))objc_msgSend)(svc, sel_registerName("openApplication:options:withResult:"),
                @"com.apple.camera", @{}, ^(NSError *error, id result) {
                    sblog("OPENAPP FBS err=%s res=%s", error ? error.localizedDescription.UTF8String : "(nil)",
                          result ? [[result description] UTF8String] : "(nil)");
                });
            sblog("OPENAPP FBS dispatched");
            return 2;
        }
    }
    return 0;
}

/* ---- Camera.app injected side ---- */
static UIView *g_flip = nil;
static double g_scale = 2.88;
static int g_dumped = 0;

static void ui_walk(UIView *v, int depth, int *lines) {
    if (v == nil || *lines > 500) return;
    NSString *cls = NSStringFromClass([v class]);
    NSString *lbl = @"";
    @try { lbl = v.accessibilityLabel ?: @""; } @catch (id e) {}
    BOOL interesting = [v isKindOfClass:[UIControl class]] || [lbl length] > 0;
    if (!interesting) {
        for (NSString *key in @[@"flip", @"switch", @"shutter", @"cancel", @"camera", @"aspect", @"zoom", @"mode"]) {
            if ([cls.lowercaseString containsString:key]) { interesting = YES; break; }
        }
    }
    if (interesting) {
        CGRect f = [v convertRect:v.bounds toView:nil];
        sblog("UI %s cls=%s f=%.1f,%.1f %.1fx%.1f hid=%d a=%.2f lbl='%s'",
              depth ? "-" : "W", cls.UTF8String, f.origin.x, f.origin.y, f.size.width, f.size.height,
              v.hidden ? 1 : 0, v.alpha, lbl.UTF8String);
        (*lines)++;
    }
    if (g_flip == nil && depth > 0 && !v.hidden && v.alpha > 0.05) {
        NSString *ll = lbl.lowercaseString;
        NSString *lc = cls.lowercaseString;
        BOOL match = [ll containsString:@"flip"] || [ll containsString:@"switch camera"] || [ll containsString:@"switch to"] ||
                     [lc containsString:@"flipbutton"] || [lc containsString:@"flipcamera"];
        if (match) g_flip = v;
    }
    for (UIView *s in v.subviews) ui_walk(s, depth + 1, lines);
}
static void dump_cam_ui(const char *tag) {
    @try {
        @autoreleasepool {
            UIApplication *app = [UIApplication sharedApplication];
            UIScreen *scr = [UIScreen mainScreen];
            NSInteger nw = 0;
            if (!g_dumped) {
                g_dumped = 1;
                g_scale = scr.bounds.size.width > 0 ? scr.nativeBounds.size.width / scr.bounds.size.width : 2.88;
                sblog("SCR %s bounds=%.1fx%.1f native=%.1fx%.1f scale=%.3f tapscale=%.3f",
                      tag, scr.bounds.size.width, scr.bounds.size.height,
                      scr.nativeBounds.size.width, scr.nativeBounds.size.height, scr.scale, g_scale);
            }
            g_flip = nil;
            int lines = 0;
            for (UIWindow *w in app.windows) {
                if (w.hidden) continue;
                nw++;
                NSString *wc = NSStringFromClass([w class]);
                sblog("WIN %s cls=%s f=%.1f,%.1f %.1fx%.1f scene=%s", tag, wc.UTF8String,
                      w.frame.origin.x, w.frame.origin.y, w.frame.size.width, w.frame.size.height,
                      w.windowScene ? "yes" : "no");
                ui_walk(w, 0, &lines);
            }
            if (g_flip != nil) {
                CGRect f = [g_flip convertRect:g_flip.bounds toView:nil];
                sblog("FLIP %s found cls=%s center=%.1f,%.1f", tag, NSStringFromClass([g_flip class]).UTF8String,
                      f.origin.x + f.size.width / 2, f.origin.y + f.size.height / 2);
            } else {
                sblog("FLIP %s NOTFOUND windows=%d lines=%d", tag, nw, lines);
            }
        }
    } @catch (id e) { sblog("UI EXC %s", [[e description] UTF8String]); }
}
static void tap_flip(const char *tag) {
    @try {
        @autoreleasepool {
            double px = 922.0, py = 2186.0;
            if (g_flip != nil) {
                CGRect f = [g_flip convertRect:g_flip.bounds toView:nil];
                px = (f.origin.x + f.size.width / 2) * g_scale;
                py = (f.origin.y + f.size.height / 2) * g_scale;
                sblog("TAPFLIP %s using=view px=%.0f,%.0f", tag, px, py);
            } else {
                sblog("TAPFLIP %s using=fallback px=%.0f,%.0f", tag, px, py);
            }
            char cmd[64]; snprintf(cmd, sizeof(cmd), "tap %.0f %.0f", px, py);
            udp_send_cmd(cmd);
        }
    } @catch (id e) { sblog("TAPFLIP EXC %s", [[e description] UTF8String]); }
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
static void cam_after(double t, const char *tag, void (^blk)(void)) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(t * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        on_main(tag, blk);
    });
}
__attribute__((constructor)) static void sbopen_init(void) {
    const char *prog = getprogname() ? getprogname() : "?";
    sblog("ctor v25vib pid=%d uid=%d prog=%s", getpid(), getuid(), prog);
    if (strcmp(prog, "Camera") == 0) {
        cam_after(7, "cam-t7-dump", ^{ dump_cam_ui("t7"); });
        cam_after(10, "cam-t10-flip", ^{ tap_flip("t10"); });
        cam_after(24, "cam-t24-dump", ^{ dump_cam_ui("t24"); });
        cam_after(27, "cam-t27-flip", ^{ tap_flip("t27"); });
        cam_after(41, "cam-t41-dump", ^{ dump_cam_ui("t41"); });
        cam_after(46, "cam-t46-dump", ^{ dump_cam_ui("t46"); });
        return;
    }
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
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(156 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        on_main("t156-vibrate", ^{
            sblog("VIBRATE t156 AudioServicesPlaySystemSound(4095)");
            AudioServicesPlaySystemSound(4095);
        });
    });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(158 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        on_main("t158-vibrate", ^{
            sblog("VIBRATE t158 AudioServicesPlaySystemSound(4095)");
            AudioServicesPlaySystemSound(4095);
        });
    });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(162 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        on_main("t162-open-cam", ^{
            sblog("LOCK t160=%d", is_locked());
            int r = open_camera_app();
            if (r <= 0) {
                sblog("OPENAPP failed r=%d fallback CC selfie", r);
                udp_send_cmd("swipe 820 105 876 648 300");
                udp_send_cmd("swipe 878 1355 878 1355 650");
                udp_send_cmd("tap 636 1382");
            }
        });
    });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(170 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        on_main("t170", ^{ sblog("LOCK t170=%d", is_locked()); });
    });
}
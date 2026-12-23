/* v24: unlock, open CC, longpress Camera tile to get 2-item context menu, tap cell2 (photo/selfie action, not video cell1) */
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
static void dump_menu(void) {
    @try {
        @autoreleasepool {
            UIApplication *app = [UIApplication sharedApplication];
            for (UIWindow *w in app.windows) {
                NSString *wc = NSStringFromClass([w class]);
                if (w.hidden || ![wc containsString:@"ControlCenter"]) continue;
                NSMutableArray *q = [NSMutableArray arrayWithObject:w];
                int n = 0;
                while ([q count] > 0 && n < 1500) {
                    UIView *v = [q objectAtIndex:0]; [q removeObjectAtIndex:0]; n++;
                    if ([v isKindOfClass:objc_getClass("_UIContextMenuCell")] || [v isKindOfClass:objc_getClass("_UIContextMenuView")] || [v isKindOfClass:[UILabel class]]) {
                        CGRect f = [v convertRect:v.bounds toView:nil];
                        NSString *txt = [v isKindOfClass:[UILabel class]] ? [(UILabel *)v text] : @"";
                        sblog("MENU %s f=%.1f,%.1f %.1fx%.1f hid=%d text='%s'", [NSStringFromClass([v class]) UTF8String] ?: "?", f.origin.x, f.origin.y, f.size.width, f.size.height, v.hidden ? 1 : 0, txt ? [txt UTF8String] : "");
                    }
                    for (UIView *s in [v subviews]) [q addObject:s];
                }
            }
        }
    } @catch (id e) { sblog("MENU EXC %s", [[e description] UTF8String]); }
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
    sblog("ctor v24 pid=%d uid=%d prog=%s", getpid(), getuid(), prog);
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
        on_main("t162-longpress-camera", ^{
            sblog("LOCK t162=%d", is_locked());
            udp_send_cmd("swipe 878 1355 878 1355 650");
        });
    });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(166 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        on_main("t166-dump-menu", ^{
            sblog("LOCK t166=%d", is_locked());
            dump_menu();
            sblog("TAP menu cell2 px=636,1382");
            udp_send_cmd("tap 636 1382");
        });
    });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(174 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        on_main("t174-check", ^{
            sblog("LOCK t174=%d", is_locked());
        });
    });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(220 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        on_main("t220", ^{
            sblog("LOCK t220=%d", is_locked());
        });
    });
}

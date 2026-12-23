/* v21: unlock retry, FBSOpenApplicationService openApplication on main, fallback openURL */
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
#import <dlfcn.h>
static volatile int g_fbs_ok;
static void sblog(const char *fmt, ...) { va_list ap; char buf[1024]; int fd; va_start(ap, fmt); vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap); fd = open("/private/var/local/sbopen_sb.log", O_WRONLY | O_CREAT | O_APPEND, 0666); if (fd >= 0) { dprintf(fd, "sbopen[%d]: %s\n", getpid(), buf); fsync(fd); close(fd); } }
static id sb_shared_from(const char *clsname, const char *n1, const char *n2) { Class c = objc_getClass(clsname); if (c == Nil) return nil; const char *names[] = { n1, n2, NULL }; for (int i = 0; names[i]; i++) { SEL s = sel_registerName(names[i]); if (class_getClassMethod(c, s) != NULL) { id r = ((id (*)(id, SEL))objc_msgSend)((id)c, s); if (r != nil) return r; } } return nil; }
static int is_locked(void) { id mgr = sb_shared_from("SBLockScreenManager", "sharedInstance", "sharedInstanceIfExists"); if (mgr != nil) { SEL s2 = sel_registerName("isUILocked"); if ([mgr respondsToSelector:s2]) return ((BOOL (*)(id, SEL))objc_msgSend)(mgr, s2) ? 1 : 0; } return -2; }
static int udp_send_cmd(const char *cmd) { int fd = socket(AF_INET, SOCK_DGRAM, 0); if (fd < 0) return -1; struct sockaddr_in dst; memset(&dst, 0, sizeof(dst)); dst.sin_len = sizeof(dst); dst.sin_family = AF_INET; dst.sin_port = htons(5141); dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK); ssize_t n = sendto(fd, cmd, strlen(cmd), 0, (struct sockaddr *)&dst, sizeof(dst)); int err = errno; close(fd); sblog("UDP '%s' -> %zd errno=%d", cmd, n, err); return (int)n; }
static void try_fbs_open(void) { void *h = dlopen("/System/Library/PrivateFrameworks/FrontBoardServices.framework/FrontBoardServices", RTLD_NOW); Class svcClass = objc_getClass("FBSOpenApplicationService"); Class optClass = objc_getClass("FBSOpenApplicationOptions"); sblog("FBS handle=%p svcClass=%p optClass=%p", h, svcClass, optClass); if (svcClass == Nil) return; id svc = ((id (*)(id, SEL))objc_msgSend)((id)svcClass, sel_registerName("serviceWithDefaultShellEndpoint")); id opts = nil; if (optClass != Nil && class_getClassMethod(optClass, sel_registerName("optionsWithDictionary:")) != NULL) opts = ((id (*)(id, SEL, id))objc_msgSend)((id)optClass, sel_registerName("optionsWithDictionary:"), @{ @"__UnlockDevice": @YES }); sblog("FBS service=%p options=%p", svc, opts); if (svc == nil) return; void (^completion)(id, id) = [^(id response, id err) { sblog("FBS completion response=%p err=%p", response, err); if (response != nil && err == nil) g_fbs_ok = 1; else if (err != nil) sblog("FBS errdesc=%s", [[err description] UTF8String] ?: "?"); } copy]; ((void (*)(id, SEL, id, id, id))objc_msgSend)(svc, sel_registerName("openApplication:withOptions:completion:"), @"com.apple.camera", opts, completion); }
static void try_launch_camera(void) { UIApplication *app = [UIApplication sharedApplication]; NSURL *u = [NSURL URLWithString:@"camera://"]; SEL ou2 = sel_registerName("openURL:options:completionHandler:"); if ([app respondsToSelector:ou2]) { typedef void (^Comp)(BOOL); ((void (*)(id, SEL, id, id, Comp))objc_msgSend)(app, ou2, u, @{}, ^(BOOL success) { sblog("openURL completion success=%d", success ? 1 : 0); }); } }
static void dump_wins(void) { @try { @autoreleasepool { UIApplication *app = [UIApplication sharedApplication]; NSArray *wins = app.windows; sblog("WINS n=%lu state=%ld", (unsigned long)[wins count], (long)app.applicationState); for (UIWindow *w in wins) { CGRect f = w.frame; sblog("W %s f=%.0f,%.0f %.0fx%.0f hid=%d root=%s", [NSStringFromClass([w class]) UTF8String] ?: "?", f.origin.x, f.origin.y, f.size.width, f.size.height, w.hidden ? 1 : 0, [NSStringFromClass([w.rootViewController class]) UTF8String] ?: "nil"); } } } @catch (id e) { sblog("WINS EXC %s", [[e description] UTF8String]); } }
static void on_main(const char *tag, void (^blk)(void)) { dispatch_async(dispatch_get_main_queue(), ^{ @try { @autoreleasepool { sblog("MAIN enter %s", tag); blk(); sblog("MAIN exit %s", tag); } } @catch (id e) { sblog("MAIN %s EXC %s", tag, [[e description] UTF8String]); } }); }
__attribute__((constructor)) static void sbopen_init(void) { const char *prog = getprogname() ? getprogname() : "?"; sblog("ctor v21 pid=%d uid=%d prog=%s", getpid(), getuid(), prog);
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(150 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{ on_main("t150-unlock", ^{ sblog("LOCK t150=%d", is_locked()); udp_send_cmd("swipe 451 2339 532 698 300"); }); });
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(154 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{ on_main("t154", ^{ int lk = is_locked(); sblog("LOCK t154=%d", lk); if (lk != 0) udp_send_cmd("swipe 540 2200 540 650 350"); }); });
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(159 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{ on_main("t159", ^{ int lk = is_locked(); sblog("LOCK t159=%d", lk); if (lk != 0) udp_send_cmd("swipe 451 2339 532 698 300"); }); });
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(164 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{ on_main("t164-fbs", ^{ int lk = is_locked(); sblog("LOCK t164=%d", lk); if (lk == 0) try_fbs_open(); else sblog("LAUNCH skipped locked"); }); });
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(168 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{ on_main("t168-fallback", ^{ sblog("FBS status ok=%d", g_fbs_ok); if (!g_fbs_ok) { sblog("fallback openURL"); try_launch_camera(); } }); });
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(200 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{ on_main("t200", ^{ sblog("LOCK t200=%d", is_locked()); dump_wins(); }); });
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(240 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{ on_main("t240", ^{ sblog("LOCK t240=%d", is_locked()); }); });
}

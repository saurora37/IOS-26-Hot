/* v36: clean camera verification: no risky haptic diag, kill stale Camera and relaunch, fixed flip fallback; based on v31. */
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#import <objc/runtime.h>
#import <objc/message.h>
#import <dispatch/dispatch.h>
#import <dlfcn.h>
#import <fcntl.h>
#import <stdarg.h>
#import <stdio.h>
#import <string.h>
#import <sys/socket.h>
#import <netinet/in.h>
#import <arpa/inet.h>
#import <errno.h>
#import <unistd.h>
#import <sys/stat.h>
#import <sys/sysctl.h>
#import <signal.h>
#import <errno.h>

static int sb_debug_enabled(void) {
    static int cached = -1;
    if (cached < 0) { struct stat st; cached = (stat("/private/var/local/hakios.debug", &st) == 0); }
    return cached;
}
static void sblog(const char *fmt, ...) {
    if (!sb_debug_enabled()) return;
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
static void kill_stale_camera(void) {
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_ALL, 0 };
    size_t len = 0;
    if (sysctl(mib, 4, NULL, &len, NULL, 0) != 0 || len == 0) { sblog("KILL camera sysctl size failed"); return; }
    struct kinfo_proc *kp = (struct kinfo_proc *)malloc(len);
    if (kp == NULL) return;
    if (sysctl(mib, 4, kp, &len, NULL, 0) == 0) {
        int n = (int)(len / sizeof(struct kinfo_proc));
        for (int i = 0; i < n; i++) {
            const char *nm = kp[i].kp_proc.p_comm;
            int pid = kp[i].kp_proc.p_pid;
            if (pid > 1 && pid != getpid() && strncmp(nm, "Camera", 16) == 0) {
                int rc = kill(pid, SIGKILL);
                sblog("KILL stale Camera pid=%d rc=%d errno=%d", pid, rc, errno);
            }
        }
    } else {
        sblog("KILL camera sysctl read failed errno=%d", errno);
    }
    free(kp);
}

static int camera_running_real(void) {
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_ALL, 0 };
    size_t len = 0;
    if (sysctl(mib, 4, NULL, &len, NULL, 0) != 0 || len == 0) return -1;
    struct kinfo_proc *kp = (struct kinfo_proc *)malloc(len);
    if (kp == NULL) return -1;
    int found = 0;
    if (sysctl(mib, 4, kp, &len, NULL, 0) == 0) {
        int n = (int)(len / sizeof(struct kinfo_proc));
        for (int i = 0; i < n; i++) {
            int pid = kp[i].kp_proc.p_pid;
            if (pid > 1 && strncmp(kp[i].kp_proc.p_comm, "Camera", 16) == 0) { found = pid; break; }
        }
    }
    free(kp);
    return found;
}
static void sb_dump_activation_methods(void) {
    static const char *cn[] = {"SBApplication","SBApplicationController","SBUIController","SBWorkspace","SBMainWorkspace","SBWorkspaceTransitionRequest","SBHomeScreenController","SpringBoard",NULL};
    int budget = 160;
    for (int k = 0; cn[k] && budget > 0; k++) {
        Class c = objc_getClass(cn[k]);
        if (c == Nil) { sblog("METH %s MISSING", cn[k]); continue; }
        unsigned int n = 0;
        Method *ms = class_copyMethodList(c, &n);
        sblog("METH %s count=%u", cn[k], n);
        for (unsigned int i = 0; i < n && ms != NULL && budget > 0; i++) {
            const char *sn = sel_getName(method_getName(ms[i]));
            if (strstr(sn,"activat")||strstr(sn,"launch")||strstr(sn,"openApplication")||strstr(sn,"foreground")||strstr(sn,"mainWorkspace")||strstr(sn,"applicationWith")) {
                sblog("METH %s - %s", cn[k], sn); budget--;
            }
        }
        if (ms) free(ms);
    }
}
static int sb_try_activate_camera(void) {
    int did = 0;
    @try {
        id uiapp = [UIApplication sharedApplication];
        sblog("ACT uiapp=%p", uiapp);
        SEL sLaunch = sel_registerName("launchApplicationWithIdentifier:suspended:");
        BOOL r1 = uiapp && [uiapp respondsToSelector:sLaunch];
        sblog("ACT resp launchApplicationWithIdentifier:suspended:=%d", r1);
        if (r1) { BOOL ok = ((BOOL (*)(id, SEL, id, BOOL))objc_msgSend)(uiapp, sLaunch, @"com.apple.camera", NO); sblog("ACT ui launch -> %d", ok); did++; }
        id ac = sb_shared_from("SBApplicationController", "sharedInstance", "sharedInstanceIfExists");
        id app = nil;
        SEL sApp = sel_registerName("applicationWithBundleIdentifier:");
        if (ac != nil && [ac respondsToSelector:sApp]) { app = ((id (*)(id, SEL, id))objc_msgSend)(ac, sApp, @"com.apple.camera"); }
        sblog("ACT ac=%p app=%p", ac, app);
        id ws = sb_shared_from("SBWorkspace", "mainWorkspace", "sharedInstance");
        if (ws == nil) ws = sb_shared_from("SBMainWorkspace", "sharedInstance", "mainWorkspace");
        sblog("ACT ws=%p", ws);
        id uic = sb_shared_from("SBUIController", "sharedInstance", "sharedInstanceIfExists");
        sblog("ACT uic=%p", uic);
        SEL sAct1 = sel_registerName("_activateApplication:");
        SEL sAct2 = sel_registerName("_activateApplication:withURL:");
        SEL sLau1 = sel_registerName("_launchApplication:");
        if (uic != nil && app != nil) {
          BOOL a1 = [uic respondsToSelector:sAct1], a2 = [uic respondsToSelector:sAct2];
          sblog("ACT uic resp act1=%d act2=%d", a1, a2);
          if (a1) { ((void (*)(id, SEL, id))objc_msgSend)(uic, sAct1, app); sblog("ACT uic _activateApplication: sent"); did++; }
          if (!a1 && a2) { ((void (*)(id, SEL, id, id))objc_msgSend)(uic, sAct2, app, nil); sblog("ACT uic _activateApplication:withURL: sent"); did++; }
        }
        if (ws != nil && app != nil) {
          BOOL a1 = [ws respondsToSelector:sAct1], l1 = [ws respondsToSelector:sLau1];
          sblog("ACT ws resp act1=%d launch1=%d", a1, l1);
          if (a1) { ((void (*)(id, SEL, id))objc_msgSend)(ws, sAct1, app); sblog("ACT ws _activateApplication: sent"); did++; }
          else if (l1) { ((void (*)(id, SEL, id))objc_msgSend)(ws, sLau1, app); sblog("ACT ws _launchApplication: sent"); did++; }
        }
        if (app != nil) {
          BOOL wa = [app respondsToSelector:sAct1]; BOOL wa2 = [app respondsToSelector:sAct2]; BOOL w0 = [app respondsToSelector:sel_registerName("_activateApplication")];
          sblog("ACT app resp act1=%d act2=%d act0=%d", wa, wa2, w0);
        }
        if (uiapp != nil && app != nil && [uiapp respondsToSelector:sAct2]) { ((void (*)(id, SEL, id, id))objc_msgSend)(uiapp, sAct2, app, nil); sblog("ACT uiapp _activateApplication:withURL: sent"); did++; }
    } @catch (id e) { sblog("ACT EXC %s", [[e description] UTF8String]); }
    return did;
}


static void sb_log_type(const char *cls, const char *sel) {
    Class c = objc_getClass(cls);
    if (c == Nil) { sblog("TYPE %s %s class=MISSING", cls, sel); return; }
    Method m = class_getInstanceMethod(c, sel_registerName(sel));
    if (m == NULL) { sblog("TYPE %s %s NOTFOUND", cls, sel); return; }
    sblog("TYPE %s %s -> %s", cls, sel, method_getTypeEncoding(m));
}
static void sb_dump_types(void) {
    sb_log_type("SBApplication", "launchFromIcon:location:context:");
    sb_log_type("SBApplication", "icon:launchFromLocation:context:");
    sb_log_type("SBUIController", "activateApplication:fromIcon:location:activationSettings:actions:");
    sb_log_type("SBUIController", "_activateWorkspaceEntity:fromIcon:location:validator:");
    sb_log_type("SBUIController", "_activateApplicationFromAccessibility:");
    sb_log_type("SBIconController", "iconForIdentifier:");
    sb_log_type("SBIconController", "applicationIconForBundleIdentifier:");
    sb_log_type("SBIconController", "leafIconForIdentifier:");
    sb_log_type("SBIconController", "launchFromIcon:location:context:");
    sb_log_type("SBIconModel", "leafIconForIdentifier:");
    sb_log_type("SBHIconManager", "leafIconForIdentifier:");
    sb_log_type("SBApplicationController", "applicationIconForBundleIdentifier:");
    sb_log_type("SBHomeScreenController", "applicationIconForBundleIdentifier:");
    sb_log_type("SBHomeScreenController", "iconManager:launchIcon:location:animated:completionHandler:");
    sb_log_type("SBHomeScreenController", "_launchFromIconView:withActions:modifierFlags:");
}
static id sb_icon_from(id obj, const char *selname, id arg) {
    if (obj == nil) return nil;
    SEL sel = sel_registerName(selname);
    if (![obj respondsToSelector:sel]) return nil;
    id icon = nil;
    @try { icon = ((id (*)(id, SEL, id))objc_msgSend)(obj, sel, arg); } @catch (id e) { sblog("ICON %s EXC %s", selname, [[e description] UTF8String]); }
    return icon;
}
static id sb_find_camera_icon(void) {
    id icon = nil;
    @try {
        id ic = sb_shared_from("SBIconController", "sharedInstance", "sharedInstanceIfExists");
        if (!icon) icon = sb_icon_from(ic, "applicationIconForBundleIdentifier:", @"com.apple.camera");
        if (!icon) icon = sb_icon_from(ic, "leafIconForIdentifier:", @"com.apple.camera");
        if (!icon) icon = sb_icon_from(ic, "iconForIdentifier:", @"com.apple.camera");
        if (!icon && ic != nil) {
            id model = nil;
            @try { if ([ic respondsToSelector:sel_registerName("iconModel")]) model = ((id (*)(id, SEL))objc_msgSend)(ic, sel_registerName("iconModel")); } @catch (id e) {}
            if (!model) { @try { model = [ic valueForKey:@"iconModel"]; } @catch (id e) {} }
            if (!icon) icon = sb_icon_from(model, "leafIconForIdentifier:", @"com.apple.camera");
            sblog("ICON ic=%p iconModel=%p", ic, model);
        }
        if (!icon) {
            id hs = sb_shared_from("SBHomeScreenController", "sharedInstance", "sharedInstanceIfExists");
            if (!icon) icon = sb_icon_from(hs, "applicationIconForBundleIdentifier:", @"com.apple.camera");
            sblog("ICON hs=%p", hs);
        }
        if (!icon) {
            id ac = sb_shared_from("SBApplicationController", "sharedInstance", "sharedInstanceIfExists");
            if (!icon) icon = sb_icon_from(ac, "applicationIconForBundleIdentifier:", @"com.apple.camera");
        }
    } @catch (id e) { sblog("ICON outer EXC %s", [[e description] UTF8String]); }
    return icon;
}
static int sb_try_activate_camera_v2(void) {
    int did = 0;
    @try {
        id ac = sb_shared_from("SBApplicationController", "sharedInstance", "sharedInstanceIfExists");
        SEL sApp = sel_registerName("applicationWithBundleIdentifier:");
        id app = (ac && [ac respondsToSelector:sApp]) ? ((id (*)(id, SEL, id))objc_msgSend)(ac, sApp, @"com.apple.camera") : nil;
        id icon = sb_find_camera_icon();
        sblog("ACT2 ac=%p app=%p icon=%p iconDesc=%s", ac, app, icon, icon ? [[icon description] UTF8String] : "(nil)");
        SEL sLF = sel_registerName("launchFromIcon:location:context:");
        BOOL rLF = app && [app respondsToSelector:sLF];
        sblog("ACT2 app resp launchFromIcon:location:context:=%d", rLF);
        if (rLF && icon != nil) {
            @try {
                ((void (*)(id, SEL, id, id, id))objc_msgSend)(app, sLF, icon, nil, nil);
                sblog("ACT2 app launchFromIcon sent"); did++;
            } @catch (id e) { sblog("ACT2 launchFromIcon EXC %s", [[e description] UTF8String]); }
        }
        SEL sIL = sel_registerName("icon:launchFromLocation:context:");
        BOOL rIL = app && [app respondsToSelector:sIL];
        sblog("ACT2 app resp icon:launchFromLocation:context:=%d", rIL);
        if (did == 0 && rIL) {
            @try {
                ((void (*)(id, SEL, id, id, id))objc_msgSend)(app, sIL, icon, nil, nil);
                sblog("ACT2 app icon:launchFromLocation sent"); did++;
            } @catch (id e) { sblog("ACT2 icon:launchFromLocation EXC %s", [[e description] UTF8String]); }
        }
        id uic = sb_shared_from("SBUIController", "sharedInstance", "sharedInstanceIfExists");
        SEL sAFA = sel_registerName("activateApplication:fromIcon:location:activationSettings:actions:");
        if (uic && app && icon != nil && [uic respondsToSelector:sAFA]) {
            @try {
                ((void (*)(id, SEL, id, id, id, id, id))objc_msgSend)(uic, sAFA, app, icon, nil, nil, nil);
                sblog("ACT2 uic activateApplication sent"); did++;
            } @catch (id e) { sblog("ACT2 uic activate EXC %s", [[e description] UTF8String]); }
        }
        if (did == 0) {
            id uiapp = [UIApplication sharedApplication];
            SEL sLaunch = sel_registerName("launchApplicationWithIdentifier:suspended:");
            if (uiapp && [uiapp respondsToSelector:sLaunch]) {
                BOOL ok = ((BOOL (*)(id, SEL, id, BOOL))objc_msgSend)(uiapp, sLaunch, @"com.apple.camera", NO);
                sblog("ACT2 fallback ui launch -> %d", ok); did++;
            }
        }
    } @catch (id e) { sblog("ACT2 EXC %s", [[e description] UTF8String]); }
    return did;
}

static int open_camera_app(void) {
    usleep(700000);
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

/* ---- CoreHaptics test (same sequence as upstream sound_test haptic) ---- */
static id haptic_constant(const char *name) {
    static void *fw;
    if (fw == NULL) {
        fw = dlopen("/System/Library/Frameworks/CoreHaptics.framework/CoreHaptics", RTLD_NOW);
        if (fw == NULL) { sblog("HAPTIC dlopen failed: %s", dlerror() ? dlerror() : "?"); return nil; }
    }
    void *sym = dlsym(fw, name);
    if (sym == NULL) return nil;
    __unsafe_unretained id *constant = (__unsafe_unretained id *)sym;
    return *constant;
}
static id haptic_parameter(const char *name, float value) {
    id p = ((id (*)(id, SEL))objc_msgSend)((id)objc_getClass("CHHapticEventParameter"), sel_registerName("alloc"));
    return ((id (*)(id, SEL, id, float))objc_msgSend)(p, sel_registerName("initWithParameterID:value:"), haptic_constant(name), value);
}
static id haptic_event(double at, double duration, float intensity, float sharpness) {
    id p1 = haptic_parameter("CHHapticEventParameterIDHapticIntensity", intensity);
    id p2 = haptic_parameter("CHHapticEventParameterIDHapticSharpness", sharpness);
    NSArray *params = [NSArray arrayWithObjects:p1, p2, nil];
    id event = ((id (*)(id, SEL))objc_msgSend)((id)objc_getClass("CHHapticEvent"), sel_registerName("alloc"));
    if (duration > 0) {
        return ((id (*)(id, SEL, id, id, double, double))objc_msgSend)(event,
            sel_registerName("initWithEventType:parameters:relativeTime:duration:"),
            haptic_constant("CHHapticEventTypeHapticContinuous"), params, at, duration);
    }
    return ((id (*)(id, SEL, id, id, double))objc_msgSend)(event, sel_registerName("initWithEventType:parameters:relativeTime:"),
        haptic_constant("CHHapticEventTypeHapticTransient"), params, at);
}

static void log_nserr(const char *what, id err) {
    if (err == nil) { sblog("%s err=nil", what); return; }
    @try {
        const char *d = [[err description] UTF8String];
        const char *dom = [[err domain] UTF8String];
        long code = (long)[err code];
        const char *ui = [[err userInfo] description].UTF8String;
        sblog("%s err=%s domain=%s code=%ld userinfo=%s", what, d ? d : "?", dom ? dom : "?", code, ui ? ui : "(nil)");
    } @catch (id e) { sblog("%s err-desc EXC %s", what, [[e description] UTF8String]); }
}
static void play_with_engine(const char *tag, id engine) {
    if (engine == nil) return;
    id err = nil;
    BOOL started = ((BOOL (*)(id, SEL, id *))objc_msgSend)(engine, sel_registerName("startAndReturnError:"), &err);
    sblog("HAPTIC %s engine %s", tag, started ? "started" : "FAILED");
    if (!started) { log_nserr("HAPTIC start", err); return; }
    id e1 = haptic_event(0.0, 0.0, 1.0f, 0.7f);
    id e2 = haptic_event(0.15, 1.0, 0.8f, 0.5f);
    id e3 = haptic_event(1.25, 0.0, 0.6f, 0.7f);
    NSArray *events = [NSArray arrayWithObjects:e1, e2, e3, nil];
    err = nil;
    id pattern = ((id (*)(id, SEL))objc_msgSend)((id)objc_getClass("CHHapticPattern"), sel_registerName("alloc"));
    pattern = ((id (*)(id, SEL, id, id, id *))objc_msgSend)(pattern, sel_registerName("initWithEvents:parameters:error:"), events, @[], &err);
    if (pattern == nil) { log_nserr("HAPTIC pattern", err); return; }
    err = nil;
    id player = ((id (*)(id, SEL, id, id *))objc_msgSend)(engine, sel_registerName("createPlayerWithPattern:error:"), pattern, &err);
    if (player == nil) { log_nserr("HAPTIC player", err); return; }
    err = nil;
    BOOL playing = ((BOOL (*)(id, SEL, double, id *))objc_msgSend)(player, sel_registerName("startAtTime:error:"), 0.0, &err);
    sblog("HAPTIC %s pattern %s", tag, playing ? "started" : "FAILED");
    if (!playing) { log_nserr("HAPTIC play", err); return; }
    usleep(1900000);
    ((void (*)(id, SEL, id))objc_msgSend)(engine, sel_registerName("stopWithCompletionHandler:"), nil);
    sblog("HAPTIC %s done", tag);
}
static void haptic_diag(const char *tag) {
    @try {
        @autoreleasepool {
            Class engineClass = objc_getClass("CHHapticEngine");
            sblog("HDIAG %s class=%p", tag, engineClass);
            if (engineClass == Nil) return;
            id caps = ((id (*)(id, SEL))objc_msgSend)((id)engineClass, sel_registerName("capabilitiesForHardware"));
            sblog("HDIAG %s caps=%s", tag, caps ? [[caps description] UTF8String] : "(nil)");
            if (caps != nil) {
                const char *sels[] = { "supportsHaptics", "supports1stPartyHaptics", "supportsHapticPlayback", "supportsHapticServer", "supportsAudio", "supportsAudioPlayback", NULL };
                for (int i = 0; sels[i]; i++) {
                    SEL s = sel_registerName(sels[i]);
                    if ([caps respondsToSelector:s]) {
                        BOOL b = ((BOOL (*)(id, SEL))objc_msgSend)(caps, s);
                        sblog("HDIAG %s caps.%s=%d", tag, sels[i], b ? 1 : 0);
                    } else sblog("HDIAG %s caps.%s=(absent)", tag, sels[i]);
                }
            }
            /* Direct kernel haptic node test: the driver accepts a single 't' byte as one click. */
            int fd = open("/dev/hakios-haptic", O_WRONLY | O_NONBLOCK);
            sblog("HDIAG %s haptic-node fd=%d errno=%d", tag, fd, errno);
            if (fd >= 0) {
                for (int i = 0; i < 3; i++) {
                    ssize_t w = write(fd, "t", 1);
                    sblog("HDIAG %s haptic-node write[%d]=%zd errno=%d", tag, i, w, errno);
                    usleep(180000);
                }
                close(fd);
            }
            /* CoreHaptics default path. */
            id err = nil;
            id engine = ((id (*)(id, SEL))objc_msgSend)((id)engineClass, sel_registerName("alloc"));
            engine = ((id (*)(id, SEL, id *))objc_msgSend)(engine, sel_registerName("initAndReturnError:"), &err);
            sblog("HDIAG %s init engine=%p", tag, engine);
            if (engine != nil) play_with_engine(tag, engine);
            else log_nserr("HDIAG init", err);
            /* Alternative initialisers: audio session nil and session ID 0. */
            if (engine == nil) {
                err = nil;
                id e2 = ((id (*)(id, SEL))objc_msgSend)((id)engineClass, sel_registerName("alloc"));
                e2 = ((id (*)(id, SEL, id, id *))objc_msgSend)(e2, sel_registerName("initWithAudioSession:error:"), nil, &err);
                sblog("HDIAG %s initAudioSessionNil engine=%p", tag, e2);
                if (e2 != nil) play_with_engine("audioNil", e2); else log_nserr("HDIAG initAudioSessionNil", err);
            }
            if (engine == nil) {
                err = nil;
                id e3 = ((id (*)(id, SEL))objc_msgSend)((id)engineClass, sel_registerName("alloc"));
                e3 = ((id (*)(id, SEL, int, id *))objc_msgSend)(e3, sel_registerName("initWithAudioSessionID:error:"), 0, &err);
                sblog("HDIAG %s initAudioSessionID0 engine=%p", tag, e3);
                if (e3 != nil) play_with_engine("audioID0", e3); else log_nserr("HDIAG initAudioSessionID0", err);
            }
            /* UIKit feedback generator path (what system taps use). */
            Class genClass = objc_getClass("UIImpactFeedbackGenerator");
            if (genClass != Nil) {
                id gen = ((id (*)(id, SEL, long))objc_msgSend)(((id (*)(id, SEL))objc_msgSend)((id)genClass, sel_registerName("alloc")),
                    sel_registerName("initWithStyle:"), 2);
                ((void (*)(id, SEL))objc_msgSend)(gen, sel_registerName("prepare"));
                ((void (*)(id, SEL))objc_msgSend)(gen, sel_registerName("impactOccurred"));
                sblog("HDIAG %s UIImpactFeedbackGenerator fired", tag);
            } else sblog("HDIAG %s UIImpactFeedbackGenerator absent", tag);
        }
    } @catch (id e) { sblog("HDIAG %s EXC %s", tag, [[e description] UTF8String]); }
}

static void do_core_haptic(const char *tag) {
    @try {
        @autoreleasepool {
            if (haptic_constant("CHHapticEventTypeHapticTransient") == nil) {
                sblog("HAPTIC %s no CoreHaptics", tag); return;
            }
            id err = nil;
            id engine = ((id (*)(id, SEL))objc_msgSend)((id)objc_getClass("CHHapticEngine"), sel_registerName("alloc"));
            engine = ((id (*)(id, SEL, id *))objc_msgSend)(engine, sel_registerName("initAndReturnError:"), &err);
            if (engine == nil) {
                log_nserr("HAPTIC engineNil", err); return;
            }
            BOOL started = ((BOOL (*)(id, SEL, id *))objc_msgSend)(engine, sel_registerName("startAndReturnError:"), &err);
            sblog("HAPTIC %s engine %s %s", tag, started ? "started" : "FAILED",
                  (!started && err) ? [[err description] UTF8String] : "");
            if (!started) return;
            id e1 = haptic_event(0.0, 0.0, 1.0f, 0.7f);
            id e2 = haptic_event(0.15, 1.2, 0.8f, 0.5f);
            id e3 = haptic_event(1.45, 0.0, 0.6f, 0.7f);
            NSArray *events = [NSArray arrayWithObjects:e1, e2, e3, nil];
            err = nil;
            id pattern = ((id (*)(id, SEL))objc_msgSend)((id)objc_getClass("CHHapticPattern"), sel_registerName("alloc"));
            pattern = ((id (*)(id, SEL, id, id, id *))objc_msgSend)(pattern, sel_registerName("initWithEvents:parameters:error:"),
                events, @[], &err);
            if (pattern == nil) {
                sblog("HAPTIC %s pattern nil err=%s", tag, err ? [[err description] UTF8String] : "(nil)"); return;
            }
            err = nil;
            id player = ((id (*)(id, SEL, id, id *))objc_msgSend)(engine, sel_registerName("createPlayerWithPattern:error:"),
                pattern, &err);
            if (player == nil) {
                sblog("HAPTIC %s player nil err=%s", tag, err ? [[err description] UTF8String] : "(nil)"); return;
            }
            BOOL playing = ((BOOL (*)(id, SEL, double, id *))objc_msgSend)(player, sel_registerName("startAtTime:error:"), 0.0, &err);
            sblog("HAPTIC %s pattern %s %s", tag, playing ? "started" : "FAILED",
                  (!playing && err) ? [[err description] UTF8String] : "");
            if (!playing) return;
            usleep(2200000);
            ((void (*)(id, SEL, id))objc_msgSend)(engine, sel_registerName("stopWithCompletionHandler:"), nil);
            sblog("HAPTIC %s done", tag);
        }
    } @catch (id e) { sblog("HAPTIC %s EXC %s", tag, [[e description] UTF8String]); }
}

/* ---- Camera.app injected side ---- */
static UIView *g_flip = nil;
static UIView *g_shutter = nil;
static UIView *g_snap_view = nil;
static UIView *g_prev_view = nil;
static double g_scale_x = 2.88;
static double g_scale_y = 2.9557;
static int g_dumped = 0;
static int g_saw_snapshot = 0;
static int g_preview_hidden = -1;

static void ui_walk(UIView *v, int depth, int *lines) {
    if (v == nil || *lines > 500) return;
    NSString *cls = NSStringFromClass([v class]);
    NSString *lbl = @"";
    @try { lbl = v.accessibilityLabel ?: @""; } @catch (id e) {}
    CGRect f = [v convertRect:v.bounds toView:nil];
    sblog("V%d cls=%s f=%.1f,%.1f %.1fx%.1f hid=%d a=%.2f lbl='%s'", depth, cls.UTF8String,
          f.origin.x, f.origin.y, f.size.width, f.size.height, v.hidden ? 1 : 0, v.alpha, lbl.UTF8String);
    (*lines)++;
    if ([cls isEqualToString:@"CAMSnapshotView"] && !v.hidden && v.alpha > 0.05) {
        g_saw_snapshot++;
        if (g_snap_view == nil) g_snap_view = v;
    }
    if ([cls isEqualToString:@"CAMPreviewView"]) {
        g_preview_hidden = v.hidden ? 1 : 0;
        g_prev_view = v;
    }
    if (depth > 0 && !v.hidden && v.alpha > 0.05) {
        NSString *ll = lbl.lowercaseString;
        NSString *lc = cls.lowercaseString;
        CGRect f = [v convertRect:v.bounds toView:nil];
        if (g_flip == nil) {
            BOOL match = [ll containsString:@"flip"] || [ll containsString:@"switch camera"] || [ll containsString:@"switch to"] ||
                         [lc containsString:@"flipbutton"] || [lc containsString:@"flipcamera"];
            /* iOS 26: flip is a SwiftUI glass button at the bottom-right 48x48 (294,731). */
            if (!match && f.origin.x >= 285 && f.origin.x <= 350 && f.origin.y >= 715 && f.origin.y <= 765 &&
                f.size.width >= 40 && f.size.width <= 56 && f.size.height >= 40 && f.size.height <= 56 &&
                ([lc containsString:@"_uiinheritedview"] || [lc containsString:@"platformglassinteractionview"])) {
                match = YES;
            }
            if (match) g_flip = v;
        }
        if (g_shutter == nil) {
            if ([lc containsString:@"dynamicshuttercontrol"] || [lc containsString:@"capturebutton"]) g_shutter = v;
        }
    }
    @try {
        NSInteger n = [v accessibilityElementCount];
        if (n > 0 && n != NSNotFound && n < 64) {
            for (NSInteger i = 0; i < n && *lines <= 500; i++) {
                id e = [v accessibilityElementAtIndex:i];
                if (![e isKindOfClass:[UIAccessibilityElement class]]) continue;
                UIAccessibilityElement *ae = (UIAccessibilityElement *)e;
                NSString *al = ae.accessibilityLabel ?: @"";
                CGRect ar = ae.accessibilityFrame;
                sblog("AX%d cls=%s f=%.1f,%.1f %.1fx%.1f lbl='%s'", depth, NSStringFromClass([ae class]).UTF8String,
                      ar.origin.x, ar.origin.y, ar.size.width, ar.size.height, al.UTF8String);
                (*lines)++;
            }
        }
    } @catch (id e) {}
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
                /* SweetHID digitizer space is 1080x2400 (x/1080, y/2400), while UIKit is 375x812 points. */
                g_scale_x = scr.bounds.size.width > 0 ? 1080.0 / scr.bounds.size.width : 2.88;
                g_scale_y = scr.bounds.size.height > 0 ? 2400.0 / scr.bounds.size.height : 2.9557;
                sblog("SCR %s bounds=%.1fx%.1f native=%.1fx%.1f scale=%.3f tapscale=%.4fx%.4f",
                      tag, scr.bounds.size.width, scr.bounds.size.height,
                      scr.nativeBounds.size.width, scr.nativeBounds.size.height, scr.scale, g_scale_x, g_scale_y);
            }
            g_flip = nil;
            g_shutter = nil;
            g_saw_snapshot = 0;
            g_preview_hidden = -1;
            int lines = 0;
            for (UIWindow *w in app.windows) {
                if (w.hidden) continue;
                nw++;
                ui_walk(w, 0, &lines);
            }
            if (g_flip != nil) {
                CGRect f = [g_flip convertRect:g_flip.bounds toView:nil];
                sblog("FLIP %s found cls=%s center=%.1f,%.1f", tag, NSStringFromClass([g_flip class]).UTF8String,
                      f.origin.x + f.size.width / 2, f.origin.y + f.size.height / 2);
            } else {
                sblog("FLIP %s NOTFOUND windows=%d lines=%d", tag, nw, lines);
            }
            if (g_shutter != nil) {
                CGRect f = [g_shutter convertRect:g_shutter.bounds toView:nil];
                sblog("SHUTTER %s found cls=%s center=%.1f,%.1f uie=%d", tag, NSStringFromClass([g_shutter class]).UTF8String,
                      f.origin.x + f.size.width / 2, f.origin.y + f.size.height / 2, g_shutter.userInteractionEnabled ? 1 : 0);
            } else {
                sblog("SHUTTER %s NOTFOUND windows=%d lines=%d", tag, nw, lines);
            }
            sblog("STATE %s preview_hidden=%d snapshot=%d", tag, g_preview_hidden, g_saw_snapshot);
            { UIApplication *a = [UIApplication sharedApplication]; UIWindow *kw = nil; if (@available(iOS 15.0, *)) {} for (UIWindow *ww in a.windows) { if (ww.isKeyWindow) { kw = ww; break; } } sblog("APPSTATE %s state=%ld keywin=%d", tag, (long)a.applicationState, kw != nil); for (UIScene *sc in a.connectedScenes) { sblog("SCENE %s cls=%s act=%ld", tag, NSStringFromClass([sc class]).UTF8String, (long)sc.activationState); } }
        }
    } @catch (id e) { sblog("UI EXC %s", [[e description] UTF8String]); }
}
static UIView *hit_test_logical(double lx, double ly) {
    UIApplication *app = [UIApplication sharedApplication];
    CGPoint pt = CGPointMake(lx, ly);
    for (UIWindow *w in app.windows) {
        if (w.hidden || w.alpha < 0.05) continue;
        UIView *h = [w hitTest:pt withEvent:nil];
        if (h != nil) return h;
    }
    return nil;
}
static void tap_flip(const char *tag) {
    @try {
        @autoreleasepool {
            double lx = 318.0, ly = 755.0;
            if (g_flip != nil) {
                CGRect f = [g_flip convertRect:g_flip.bounds toView:nil];
                lx = f.origin.x + f.size.width / 2; ly = f.origin.y + f.size.height / 2;
            }
            UIView *hit = hit_test_logical(lx, ly);
            double px = lx * g_scale_x, py = ly * g_scale_y;
            sblog("TAPFLIP %s using=%s logical=%.1f,%.1f px=%.0f,%.0f hit=%s", tag, g_flip ? "view" : "fallback",
                  lx, ly, px, py, hit ? NSStringFromClass([hit class]).UTF8String : "nil");
            char cmd[64]; snprintf(cmd, sizeof(cmd), "tap %.0f %.0f", px, py);
            udp_send_cmd(cmd);
        }
    } @catch (id e) { sblog("TAPFLIP EXC %s", [[e description] UTF8String]); }
}
static void tap_shutter(const char *tag) {
    @try {
        @autoreleasepool {
            double lx = 187.5, ly = 659.0;
            if (g_shutter != nil) {
                CGRect f = [g_shutter convertRect:g_shutter.bounds toView:nil];
                lx = f.origin.x + f.size.width / 2; ly = f.origin.y + f.size.height / 2;
            }
            UIView *hit = hit_test_logical(lx, ly);
            double px = lx * g_scale_x, py = ly * g_scale_y;
            sblog("TAPSHUTTER %s using=%s logical=%.1f,%.1f px=%.0f,%.0f hit=%s", tag, g_shutter ? "view" : "fallback",
                  lx, ly, px, py, hit ? NSStringFromClass([hit class]).UTF8String : "nil");
            char cmd[64]; snprintf(cmd, sizeof(cmd), "tap %.0f %.0f", px, py);
            udp_send_cmd(cmd);
        }
    } @catch (id e) { sblog("TAPSHUTTER EXC %s", [[e description] UTF8String]); }
}
static void try_unhide_preview(const char *tag) {
    if (g_saw_snapshot > 0 && g_preview_hidden == 1 && g_snap_view != nil && g_prev_view != nil) {
        g_snap_view.hidden = YES;
        g_prev_view.hidden = NO;
        sblog("UNHIDE %s hid snapshot + showed preview", tag);
    } else {
        sblog("UNHIDE %s skipped snap=%d prev_hid=%d", tag, g_saw_snapshot, g_preview_hidden);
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
static void cam_after(double t, const char *tag, void (^blk)(void)) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(t * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        on_main(tag, blk);
    });
}
static int camera_is_running(void) {
    id ctrl = sb_shared_from("SBApplicationController", "sharedInstance", "sharedInstanceIfExists");
    if (ctrl == nil) return -1;
    id cam = ((id (*)(id, SEL))objc_msgSend)(ctrl, sel_registerName("cameraApplication"));
    if (cam == nil) return -2;
    SEL s = sel_registerName("isRunning");
    if ([cam respondsToSelector:s]) return ((BOOL (*)(id, SEL))objc_msgSend)(cam, s) ? 1 : 0;
    return -3;
}

static int g_home_tapped, g_home_labels;
static void tap_camera_walk(UIView *v, int depth) {
    if (g_home_tapped || v == nil || depth > 14) return;
    @try {
        NSString *lbl = v.accessibilityLabel ?: @"";
        NSString *ident = v.accessibilityIdentifier ?: @"";
        const char *cn = object_getClassName(v);
        if ((lbl.length > 0 || ident.length > 0) && g_home_labels < 120 && depth >= 2) {
            g_home_labels++;
            CGRect r = [v convertRect:v.bounds toView:nil];
            sblog("HOMEAX d=%d cls=%s f=%.1f,%.1f %.1fx%.1f hid=%d lbl='%s' id='%s'", depth, cn,
                  r.origin.x, r.origin.y, r.size.width, r.size.height, v.hidden ? 1 : 0,
                  lbl.UTF8String, ident.UTF8String);
        }
        /* v40: tap the real Camera app icon on the home screen so SpringBoard activates it. */
        if ([NSStringFromClass([v class]) containsString:@"IconView"] && !v.hidden) {
            id icon = nil;
            @try { icon = [v valueForKey:@"icon"]; } @catch (id e) {}
            NSMutableString *idesc = [NSMutableString stringWithString:icon ? [icon description] : @""];
            if (icon != nil) {
                @try { id bid = [icon valueForKey:@"applicationBundleID"]; if (bid) [idesc appendFormat:@" bid=%@", bid]; } @catch (id e) {}
                @try { id bid = [icon valueForKey:@"bundleIdentifier"]; if (bid) [idesc appendFormat:@" bid2=%@", bid]; } @catch (id e) {}
            }
            CGRect ir = [v convertRect:v.bounds toView:nil];
            if (g_home_labels < 120) {
                g_home_labels++;
                sblog("ICON cls=%s f=%.1f,%.1f %.1fx%.1f icon=%s", cn, ir.origin.x, ir.origin.y, ir.size.width, ir.size.height,
                      idesc.length ? [[idesc stringByReplacingOccurrencesOfString:@"\n" withString:@" "] UTF8String] : "");
            }
            if (idesc.length > 0 && [idesc containsString:@"com.apple.camera"] &&
                ir.origin.x >= -1 && ir.origin.x + ir.size.width <= 376 && ir.origin.y >= -1 && ir.origin.y < 812 && ir.size.width >= 20) {
                UIScreen *scr = [UIScreen mainScreen];
                CGFloat scx = scr.bounds.size.width > 0 ? 1080.0 / scr.bounds.size.width : 2.88;
                CGFloat scy = scr.bounds.size.height > 0 ? 2400.0 / scr.bounds.size.height : 2.9557;
                int px = (int)((ir.origin.x + ir.size.width / 2.0) * scx);
                int py = (int)((ir.origin.y + ir.size.height / 2.0) * scy);
                char cmd[64];
                snprintf(cmd, sizeof(cmd), "tap %d %d", px, py);
                g_home_tapped = 1;
                sblog("ICON TAP cls=%s f=%.1f,%.1f %.1fx%.1f -> %s", cn, ir.origin.x, ir.origin.y, ir.size.width, ir.size.height, cmd);
                udp_send_cmd(cmd);
                return;
            }
        }
        BOOL match = NO;
        if (lbl.length > 0 && ([lbl containsString:@"Camera"] || [lbl containsString:@"相机"] || [lbl containsString:@"カメラ"])) match = YES;
        if (ident.length > 0 && [ident.lowercaseString containsString:@"camera"]) match = YES;
        if (match && !v.hidden && v.alpha > 0.1) {
            CGRect r = [v convertRect:v.bounds toView:nil];
            UIScreen *scr = [UIScreen mainScreen];
            CGFloat scx = scr.bounds.size.width > 0 ? 1080.0 / scr.bounds.size.width : 2.88;
            CGFloat scy = scr.bounds.size.height > 0 ? 2400.0 / scr.bounds.size.height : 2.9557;
            if (r.size.width >= 20 && r.size.height >= 20) {
                int px = (int)((r.origin.x + r.size.width / 2.0) * scx);
                int py = (int)((r.origin.y + r.size.height / 2.0) * scy);
                char cmd[64];
                snprintf(cmd, sizeof(cmd), "tap %d %d", px, py);
                g_home_tapped = 1;
                sblog("HOMEAX tap cls=%s lbl='%s' f=%.1f,%.1f %.1fx%.1f -> %s", cn, lbl.UTF8String,
                      r.origin.x, r.origin.y, r.size.width, r.size.height, cmd);
                udp_send_cmd(cmd);
                return;
            }
        }
    } @catch (id e) {
        sblog("HOMEAX walk EXC %s", [[e description] UTF8String]);
    }
    for (UIView *sub in v.subviews) tap_camera_walk(sub, depth + 1);
}

static void tap_camera_on_home(void) {
    g_home_tapped = 0;
    g_home_labels = 0;
    UIApplication *app = [UIApplication sharedApplication];
    for (UIWindow *w in app.windows) {
        if (w.hidden) continue;
        tap_camera_walk(w, 0);
        if (g_home_tapped) break;
    }
    if (!g_home_tapped) {
        sblog("HOMEAX no camera label found; fallback tap 649 1278");
        udp_send_cmd("tap 649 1278");
    }
}

static void ensure_camera_foreground(const char *tag) {
    @try {
        id ac = sb_shared_from("SBApplicationController", "sharedInstance", "sharedInstanceIfExists");
        id app = (ac && [ac respondsToSelector:sel_registerName("applicationWithBundleIdentifier:")])
            ? ((id (*)(id, SEL, id))objc_msgSend)(ac, sel_registerName("applicationWithBundleIdentifier:"), @"com.apple.camera") : nil;
        id uic = sb_shared_from("SBUIController", "sharedInstance", "sharedInstanceIfExists");
        id icon = sb_find_camera_icon();
        int front = -1;
        @try { if (app && [app respondsToSelector:sel_registerName("isFrontmost")]) front = ((BOOL (*)(id, SEL))objc_msgSend)(app, sel_registerName("isFrontmost")) ? 1 : 0; } @catch (id e) {}
        sblog("ENSURE %s pid=%d app=%p uic=%p icon=%p front=%d", tag, camera_running_real(), app, uic, icon, front);
        if (app == nil) return;
        if (front == 1) return;
        if (uic != nil) {
            SEL sAcc = sel_registerName("_activateApplicationFromAccessibility:");
            if ([uic respondsToSelector:sAcc]) {
                ((void (*)(id, SEL, id))objc_msgSend)(uic, sAcc, app);
                sblog("ENSURE %s _activateApplicationFromAccessibility sent", tag);
            }
            SEL sAFA = sel_registerName("activateApplication:fromIcon:location:activationSettings:actions:");
            if (icon != nil && [uic respondsToSelector:sAFA]) {
                ((void (*)(id, SEL, id, id, id, id, id))objc_msgSend)(uic, sAFA, app, icon, nil, nil, nil);
                sblog("ENSURE %s activateApplication sent", tag);
            }
        }
        /* v45: process already exists; do not issue another launchFromIcon (347a showed repeated
           launch requests can leave Camera inactive). Only ask SBUIController to activate it. */
    } @catch (id e) { sblog("ENSURE %s EXC %s", tag, [[e description] UTF8String]); }
}

static void sb_dump_methods_key(const char *clsname, const char *filter, int budget, const char *tag) {
    Class c = objc_getClass(clsname);
    if (c == Nil) { sblog("DUMP %s %s MISSING", tag, clsname); return; }
    unsigned int n = 0;
    Method *ms = class_copyMethodList(c, &n);
    sblog("DUMP %s %s count=%u", tag, clsname, n);
    int shown = 0;
    for (unsigned int i = 0; i < n && ms != NULL && shown < budget; i++) {
        const char *sn = sel_getName(method_getName(ms[i]));
        if (filter && filter[0] && !strstr(sn, filter)) continue;
        sblog("DUMP %s %s - %s", tag, clsname, sn);
        shown++;
    }
    if (ms) free(ms);
}
static void sb_dump_new_methods(void) {
    sb_dump_methods_key("SBApplication", "front", 40, "v49");
    sb_dump_methods_key("SBApplication", "active", 40, "v49");
    sb_dump_methods_key("SBApplication", "launch", 30, "v49");
    sb_dump_methods_key("SBApplication", "scene", 30, "v49");
    sb_dump_methods_key("SBMainWorkspace", "open", 40, "v49");
    sb_dump_methods_key("SBMainWorkspace", "activation", 30, "v49");
    sb_dump_methods_key("SBMainWorkspace", "launch", 30, "v49");
    sb_dump_methods_key("SBIconModel", "", 40, "v49");
    sb_dump_methods_key("SBWorkspace", "activate", 40, "v49");
}
static id sb_idle_assertion = nil;
static void sb_probe_backlight_idle(const char *tag) {
    @try {
        id bc = sb_shared_from("SBBacklightController", "sharedInstance", "sharedInstanceIfExists");
        int on = -1, dim = -1; long long st = -999;
        if (bc != nil) {
            SEL sOn = sel_registerName("screenIsOn");
            if ([bc respondsToSelector:sOn]) on = ((BOOL (*)(id, SEL))objc_msgSend)(bc, sOn) ? 1 : 0;
            SEL sDim = sel_registerName("screenIsDim");
            if ([bc respondsToSelector:sDim]) dim = ((BOOL (*)(id, SEL))objc_msgSend)(bc, sDim) ? 1 : 0;
            SEL sSt = sel_registerName("backlightState");
            if ([bc respondsToSelector:sSt]) st = ((long long (*)(id, SEL))objc_msgSend)(bc, sSt);
            SEL sPrev = sel_registerName("preventIdleSleep");
            if ([bc respondsToSelector:sPrev]) ((void (*)(id, SEL))objc_msgSend)(bc, sPrev);
        }
        id coord = sb_shared_from("SBIdleTimerGlobalCoordinator", "sharedInstance", "sharedInstanceIfExists");
        SEL sAcq = sel_registerName("acquireIdleTimerDisableAssertionForReason:");
        if (coord != nil && [coord respondsToSelector:sAcq] && sb_idle_assertion == nil) {
            sb_idle_assertion = ((id (*)(id, SEL, id))objc_msgSend)(coord, sAcq, @"com.apple.camera.auto");
            sblog("SBIDLE acquire assertion=%p cls=%s", sb_idle_assertion, sb_idle_assertion ? object_getClassName(sb_idle_assertion) : "nil");
        }
        int idis = -1;
        SEL sIs = sel_registerName("isIdleTimerDisabled");
        if (coord != nil && [coord respondsToSelector:sIs]) idis = ((BOOL (*)(id, SEL))objc_msgSend)(coord, sIs) ? 1 : 0;
        sblog("BLSTATE %s on=%d dim=%d state=%lld idleAssertion=%p idleDisabled=%d", tag, on, dim, st, sb_idle_assertion, idis);
    } @catch (id e) { sblog("BLSTATE %s EXC %s", tag, [[e description] UTF8String]); }
}
static void sb_probe_cam_app_flags(const char *tag) {
    @try {
        id ac = sb_shared_from("SBApplicationController", "sharedInstance", "sharedInstanceIfExists");
        id app = nil;
        if (ac != nil && [ac respondsToSelector:sel_registerName("applicationWithBundleIdentifier:")]) {
            app = ((id (*)(id, SEL, id))objc_msgSend)(ac, sel_registerName("applicationWithBundleIdentifier:"), @"com.apple.camera");
        }
        sblog("APPFLAGS %s app=%p", tag, app);
        if (app == nil) return;
        unsigned int n = 0;
        Method *ms = class_copyMethodList([app class], &n);
        int shown = 0;
        for (unsigned int i = 0; i < n && ms != NULL && shown < 40; i++) {
            const char *sn = sel_getName(method_getName(ms[i]));
            if (method_getNumberOfArguments(ms[i]) != 2) continue;
            if (!(strstr(sn, "front") || strstr(sn, "active") || strstr(sn, "foreground") || strstr(sn, "running"))) continue;
            char rt[8] = {0};
            method_getReturnType(ms[i], rt, sizeof(rt));
            if (!(rt[0] == 'B' || rt[0] == 'c')) continue;
            @try {
                BOOL v = ((BOOL (*)(id, SEL))objc_msgSend)(app, method_getName(ms[i]));
                sblog("APPFLAG %s %s=%d", tag, sn, v ? 1 : 0);
                shown++;
            } @catch (id e) { sblog("APPFLAG %s %s EXC", tag, sn); }
        }
        if (ms) free(ms);
    } @catch (id e) { sblog("APPFLAGS %s EXC %s", tag, [[e description] UTF8String]); }
}
static void sb_dump_sb_windows(const char *tag) {
    @try {
        UIApplication *app = [UIApplication sharedApplication];
        sblog("SBWIN %s state=%ld nwin=%lu", tag, (long)app.applicationState, (unsigned long)app.windows.count);
        for (UIWindow *w in app.windows) {
            if (w.hidden || w.alpha < 0.05) continue;
            UIViewController *vc = w.rootViewController;
            sblog("SBWIN %s win cls=%s lvl=%.0f root=%s", tag, NSStringFromClass([w class]).UTF8String, (double)w.windowLevel, vc ? NSStringFromClass([vc class]).UTF8String : "nil");
            UIViewController *p = vc; int d = 0;
            while (p != nil && d < 4) {
                UIViewController *pv = p.presentedViewController;
                if (pv == nil) break;
                sblog("SBWIN %s presented[%d]=%s title=%s", tag, d, NSStringFromClass([pv class]).UTF8String, pv.title ? pv.title.UTF8String : "(nil)");
                p = pv; d++;
            }
        }
        for (UIScene *sc in app.connectedScenes) {
            sblog("SBSCENE %s cls=%s act=%ld", tag, NSStringFromClass([sc class]).UTF8String, (long)sc.activationState);
        }
    } @catch (id e) { sblog("SBWIN %s EXC %s", tag, [[e description] UTF8String]); }
}
static void sb_fbs_open(const char *tag) {
    @try {
        Class c = objc_getClass("FBSSystemService");
        if (c == Nil) { sblog("FBS %s class missing", tag); return; }
        id svc = ((id (*)(id, SEL))objc_msgSend)((id)c, sel_registerName("sharedService"));
        if (svc == nil) { sblog("FBS %s svc nil", tag); return; }
        SEL sCan = sel_registerName("canOpenApplication:reason:");
        if ([svc respondsToSelector:sCan]) {
            NSString *reason = nil;
            BOOL can = ((BOOL (*)(id, SEL, id, NSString **))objc_msgSend)(svc, sCan, @"com.apple.camera", &reason);
            sblog("FBS %s can=%d reason=%s", tag, can ? 1 : 0, reason ? reason.UTF8String : "(nil)");
        }
        SEL sOpen = sel_registerName("openApplication:options:withResult:");
        if ([svc respondsToSelector:sOpen]) {
            void (^cb)(id, id) = ^(id a, id b) {
                sblog("FBS %s RES a_cls=%s a=%s b_cls=%s b=%s", tag,
                      a ? object_getClassName(a) : "nil", a ? [[a description] UTF8String] : "(nil)",
                      b ? object_getClassName(b) : "nil", b ? [[b description] UTF8String] : "(nil)");
                if (a != nil && [a isKindOfClass:[NSError class]]) { NSError *e = (NSError *)a; sblog("FBS %s NSErrorA domain=%s code=%ld", tag, e.domain.UTF8String, (long)e.code); }
                if (b != nil && [b isKindOfClass:[NSError class]]) { NSError *e = (NSError *)b; sblog("FBS %s NSErrorB domain=%s code=%ld", tag, e.domain.UTF8String, (long)e.code); }
            };
            id cbobj = [cb copy];
            ((void (*)(id, SEL, id, id, id))objc_msgSend)(svc, sOpen, @"com.apple.camera", @{}, cbobj);
            sblog("FBS %s dispatched", tag);
        }
    } @catch (id e) { sblog("FBS %s EXC %s", tag, [[e description] UTF8String]); }
}
static int sb_idle_disabled = 0;
static void sb_disable_global_idle(const char *tag) {
    if (sb_idle_disabled) return;
    @try {
        id coord = sb_shared_from("SBIdleTimerGlobalCoordinator", "sharedInstance", "sharedInstanceIfExists");
        SEL s = sel_registerName("setIdleTimerDisabled:forReason:");
        if (coord != nil && [coord respondsToSelector:s]) {
            ((void (*)(id, SEL, BOOL, id))objc_msgSend)(coord, s, YES, @"com.apple.camera.auto");
            sb_idle_disabled = 1;
            sblog("SBIDLE %s disabled coordinator=%p", tag, coord);
        } else {
            sblog("SBIDLE %s coord=%p missing setIdleTimerDisabled:forReason:", tag, coord);
        }
    } @catch (id e) { sblog("SBIDLE %s EXC %s", tag, [[e description] UTF8String]); }
}

static void wake_screen(const char *tag) {
    @try {
        id bc = sb_shared_from("SBBacklightController", "sharedInstance", "sharedInstanceIfExists");
        int on = -1;
        SEL sOn = sel_registerName("isBacklightOn");
        if (bc != nil && [bc respondsToSelector:sOn]) on = ((BOOL (*)(id, SEL))objc_msgSend)(bc, sOn) ? 1 : 0;
        sblog("BACKLIGHT %s bc=%p on=%d", tag, bc, on);
        if (bc != nil && on != 1) {
            SEL sTurn = sel_registerName("turnOnBacklight");
            if ([bc respondsToSelector:sTurn]) {
                ((void (*)(id, SEL))objc_msgSend)(bc, sTurn);
                sblog("BACKLIGHT %s turnOnBacklight sent", tag);
            } else {
                sblog("BACKLIGHT %s turnOnBacklight missing", tag);
            }
        }
    } @catch (id e) { sblog("BACKLIGHT %s EXC %s", tag, [[e description] UTF8String]); }
}

static void sb_launch_camera_app(const char *tag) {
    @try {
        id sba = [UIApplication sharedApplication];
        SEL sL = sel_registerName("launchApplicationWithIdentifier:suspended:");
        if (sba != nil && [sba respondsToSelector:sL]) {
            sblog("SBLAUNCH %s SpringBoard launchApplicationWithIdentifier:suspended:0", tag);
            ((void (*)(id, SEL, id, BOOL))objc_msgSend)(sba, sL, @"com.apple.camera", NO);
            sblog("SBLAUNCH %s sent camPid=%d", tag, camera_running_real());
        } else {
            sblog("SBLAUNCH %s selector missing", tag);
        }
    } @catch (id e) { sblog("SBLAUNCH %s EXC %s", tag, [[e description] UTF8String]); }
}

__attribute__((constructor)) static void sbopen_init(void) {
    const char *prog = getprogname() ? getprogname() : "?";
    sblog("ctor v49 pid=%d uid=%d prog=%s", getpid(), getuid(), prog);
    sblog("sbopen v49 state-probe+fbs");
    if (strcmp(prog, "Camera") == 0) {
        cam_after(6, "cam-t6-dump", ^{ dump_cam_ui("t6"); });
        cam_after(12, "cam-t12-dump", ^{ dump_cam_ui("t12"); });
        cam_after(16, "cam-t16-dump", ^{ dump_cam_ui("t16"); });
        /* v39: watch the launch snapshot until t28, log app state, then tap/force shutter. */
        cam_after(20, "cam-t20-dump", ^{ dump_cam_ui("t20"); });
        cam_after(28, "cam-t28-dump", ^{ dump_cam_ui("t28"); try_unhide_preview("t28"); });
        cam_after(34, "cam-t34-dump", ^{ dump_cam_ui("t34"); });
        cam_after(40, "cam-t40-shutter", ^{ tap_shutter("t40"); });
        cam_after(50, "cam-t50-shutter-force", ^{
            sblog("FORCE_SHUTTER t50 cls=%s", g_shutter ? NSStringFromClass([g_shutter class]).UTF8String : "nil");
            if (g_shutter && [g_shutter isKindOfClass:[UIControl class]]) {
                [((UIControl *)g_shutter) sendActionsForControlEvents:UIControlEventTouchUpInside];
            }
        });
        cam_after(58, "cam-t58-dump", ^{ dump_cam_ui("t58"); });
        cam_after(68, "cam-t68-flip", ^{ tap_flip("t68"); });
        cam_after(78, "cam-t78-dump", ^{ dump_cam_ui("t78"); });
        cam_after(90, "cam-t90-shutter", ^{ tap_shutter("t90"); });
        cam_after(100, "cam-t100-dump", ^{ dump_cam_ui("t100"); });
        cam_after(112, "cam-t112-flip", ^{ tap_flip("t112"); });
        cam_after(122, "cam-t122-dump", ^{ dump_cam_ui("t122"); });
        cam_after(134, "cam-t134-shutter", ^{ tap_shutter("t134"); });
        cam_after(144, "cam-t144-dump", ^{ dump_cam_ui("t144"); });
        return;
    }
    /* v45: keep the screen awake from the very first seconds of SpringBoard.
       347a showed that a device that has gone to sleep/lock before t60 and is
       unlocked by a synthetic swipe ends up with Camera launched inactive
       (UIApplicationStateInactive, launch snapshot stuck). Unlock as soon as
       the lock screen is up (display still on), disable the idle timer, and
       keep tapping every 2-8s so the device never locks during the boot wait. */
    {
        int t;
        static const int ticks[] = { 1, 2, 4, 6, 8, 10, 12, 15, 18, 22, 26, 30, 35, 40, 46, 52, 58, 64, 70, 76, 82, 90, 98, 106, 114, 122, 130, 138, 146, 154, 160, 164 };
        static int was_locked = 0;
        static int idle_set = 0;
        static int cam_lock_mode = 0;
        for (t = 0; t < (int)(sizeof(ticks) / sizeof(ticks[0])); t++) {
            const int tt = ticks[t];
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(tt * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
                on_main("keepalive", ^{
                    char tag[24];
                    snprintf(tag, sizeof(tag), "t%d-keepalive", tt);
                    if (!idle_set) {
                        idle_set = 1;
                        @try {
                            UIApplication *uia = [UIApplication sharedApplication];
                            if (uia != nil && [uia respondsToSelector:@selector(setIdleTimerDisabled:)]) {
                                uia.idleTimerDisabled = YES;
                                sblog("IDLE disabled t%d", tt);
                            } else {
                                sblog("IDLE selector missing t%d", tt);
                            }
                        } @catch (id e) { sblog("IDLE EXC %s", [[e description] UTF8String]); }
                        sb_dump_new_methods();
                    }
                    sb_probe_backlight_idle(tag);
                    if (tt == 1 || tt == 18) { sb_dump_sb_windows(tag); sb_probe_cam_app_flags(tag); }
                    int lk = is_locked();
                    sblog("LOCK %s=%d", tag, lk);
                    wake_screen(tag);
                    if (lk != 0) {
                        was_locked = 1;
                        int crun = camera_running_real();
                        if (crun > 0) {
                            if (!cam_lock_mode) {
                                cam_lock_mode = 1;
                                sblog("LOCKCAM t%d camera running pid=%d while locked; keep lock-screen camera active, skip unlock swipe", tt, crun);
                            }
                        } else if (tt == 15) {
                            sblog("LOCKCAM t15 swipe bottom-right camera shortcut (real UI launch)");
                            udp_send_cmd("swipe 975 2320 975 700 300");
                        } else if (tt == 18 && crun > 0) {
                            sblog("LOCKCAM t18 camera running pid=%d; skip unlock", tt, crun);
                        } else {
                            udp_send_cmd("swipe 451 2339 532 698 300");
                        }
                    } else {
                        if (was_locked) {
                            was_locked = 0;
                            sblog("UNLOCKED t%d; swipe bottom to settle home", tt);
                            udp_send_cmd("swipe 540 2300 540 1200 200");
                        }
                        udp_send_cmd("tap 540 30");
                    }
                });
            });
        }
    }
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(166 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        on_main("t166-open-cam", ^{
            int running_before = camera_running_real();
            sblog("LOCK t165=%d camRunning=%d realPid=%d", is_locked(), camera_is_running(), running_before);
            sb_probe_backlight_idle("t165");
            sb_dump_sb_windows("t165");
            sb_probe_cam_app_flags("t165");
            wake_screen("t165");
            if (running_before <= 0) {
                kill_stale_camera();
                usleep(500000);
            } else {
                sblog("KEEP running Camera pid=%d (not killing an active camera)", running_before);
            }
            /* v46: launch Camera through SpringBoard's own launchApplicationWithIdentifier:suspended:
               (ACT2/launchFromIcon returns success but never brings the icon-less Camera app up). */
            if (running_before <= 0) {
                sb_launch_camera_app("t166");
            } else {
                sblog("KEEP running Camera pid=%d, skip launch", running_before);
            }
            sblog("SBLAUNCH t166 done camPid=%d", camera_running_real());
        });
    });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(168 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        on_main("t168-fbs", ^{
            sb_fbs_open("t168");
        });
    });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(172 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        on_main("t172-check-cam", ^{
            int run = camera_running_real();
            wake_screen("t172");
            sblog("CHECK t172 camRealRunning=%d old=%d", run, camera_is_running());
            if (run <= 0) {
                sblog("CHECK camera not running yet after ACT; wait (v45 no FBS)");
            } else {
                sblog("CHECK camera running, skip FBS");
            }
        });
    });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(176 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        on_main("t176-cam-retry", ^{
            int run = camera_running_real();
            wake_screen("t176");
            sblog("RETRY t176 camRealRunning=%d old=%d", run, camera_is_running());
            if (run <= 0) sb_launch_camera_app("t176");
            else sblog("RETRY t176 camera already running");
        });
    });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(184 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        on_main("t184-act-fallback", ^{
            int run = camera_running_real();
            sblog("ACTFALL t184 camRealRunning=%d old=%d", run, camera_is_running());
            if (run <= 0) {
                int did = 0;
                @try { did = sb_try_activate_camera_v2(); } @catch (id e) { sblog("ACTFALL t184 EXC %s", [[e description] UTF8String]); }
                sblog("ACTFALL t184 ACT did=%d camPid=%d", did, camera_running_real());
            } else sblog("ACTFALL t184 camera already running");
        });
    });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(190 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        on_main("t190-tap-icon", ^{
            int run = camera_running_real();
            sblog("TAPICON t190 camRealRunning=%d old=%d", run, camera_is_running());
            if (run <= 0) tap_camera_on_home();
            else sblog("TAPICON t190 camera already running");
        });
    });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(198 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        on_main("t198-fbs-last", ^{
            int run = camera_running_real();
            sblog("FBSLAST t198 camRealRunning=%d old=%d", run, camera_is_running());
            if (run <= 0) {
                sblog("FBSLAST t198 no process after SBLAUNCH/ACT/icon; FBS fallback");
                open_camera_app();
            }
        });
    });
    { int tt; static const int ticks_ensure[] = { 204, 214, 224, 236 };
      for (tt = 0; tt < (int)(sizeof(ticks_ensure)/sizeof(ticks_ensure[0])); tt++) {
        const int te = ticks_ensure[tt];
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(te * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
          on_main("ensure-cam-fg", ^{ char tag[24]; snprintf(tag, sizeof(tag), "t%d", te); ensure_camera_foreground(tag); });
        });
      }
    }
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(176 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        on_main("t176", ^{ sblog("LOCK t176=%d", is_locked()); });
    });
    { int tt; static const int ticks2[] = { 180, 190, 200, 210, 220, 230, 240, 250, 260, 270, 280, 290, 300 };
      for (tt = 0; tt < (int)(sizeof(ticks2)/sizeof(ticks2[0])); tt++) {
        const int t2 = ticks2[tt];
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(t2 * NSEC_PER_SEC)), dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
          on_main("lockwatch", ^{ sblog("LOCKWATCH t%d=%d", t2, is_locked()); });
        });
      }
    }
}


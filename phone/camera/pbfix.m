// libpbfix.dylib — injected into PosterBoard.
// Logs PosterBoard data-store migration / SQLite failures and relaxes
// NSURL(PBFAdditions) resource-value conformance checks that fail on HFSX.
// Stage 349 wallpaper diagnostic/fix.
#import <Foundation/Foundation.h>
#import <objc/runtime.h>
#import <objc/message.h>
#import <fcntl.h>
#import <unistd.h>
#import <stdio.h>
#import <stdarg.h>
#import <string.h>
#import <sys/stat.h>

static int pb_debug_enabled(void)
{
    static int cached = -1;
    if (cached < 0) { struct stat st; cached = (stat("/private/var/local/hakios.debug", &st) == 0); }
    return cached;
}

static void pblog(const char *fmt, ...)
{
    if (!pb_debug_enabled()) return;
    char buf[4096];
    int n = snprintf(buf, sizeof(buf), "[pbfix] ");
    va_list ap;
    va_start(ap, fmt);
    n += vsnprintf(buf + n, sizeof(buf) - n, fmt, ap);
    va_end(ap);
    if (n > (int)sizeof(buf) - 2) n = (int)sizeof(buf) - 2;
    if (n < 0 || buf[n - 1] != '\n') buf[n++] = '\n';
    int fd = open("/private/var/local/pbfix.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd >= 0) {
        ssize_t wr = write(fd, buf, (size_t)n);
        (void)wr;
        close(fd);
    }
}

static const char *objstr(id o)
{
    if (o == nil) return "(nil)";
    NSString *s = [o description];
    const char *p = s ? [s UTF8String] : NULL;
    return p ? p : "(null)";
}

static const char *errstr(NSError *e)
{
    if (e == nil) return "(nil)";
    NSString *s = [NSString stringWithFormat:@"%@ code=%ld desc=%@", [e domain], (long)[e code], [e localizedDescription]];
    return [s UTF8String];
}

static void swizzle_class(Class cls, const char *selname, IMP repl, IMP *out_orig)
{
    SEL sel = sel_registerName(selname);
    Method m = cls ? class_getClassMethod(cls, sel) : NULL;
    if (m == NULL) {
        pblog("swizzle_class MISSING class=%s sel=%s", cls ? class_getName(cls) : "(null)", selname);
        if (out_orig) *out_orig = NULL;
        return;
    }
    if (out_orig) *out_orig = method_getImplementation(m);
    method_setImplementation(m, repl);
    pblog("swizzled_class class=%s sel=%s enc=%s", class_getName(cls), selname, method_getTypeEncoding(m) ?: "?");
}

static void swizzle(Class cls, const char *selname, IMP repl, IMP *out_orig)
{
    SEL sel = sel_registerName(selname);
    Method m = cls ? class_getInstanceMethod(cls, sel) : NULL;
    if (m == NULL) {
        pblog("swizzle MISSING class=%s sel=%s", cls ? class_getName(cls) : "(null)", selname);
        if (out_orig) *out_orig = NULL;
        return;
    }
    if (out_orig) *out_orig = method_getImplementation(m);
    method_setImplementation(m, repl);
    pblog("swizzled class=%s sel=%s enc=%s", class_getName(cls), selname, method_getTypeEncoding(m) ?: "?");
}

// ---------------------------------------------------------------------------
// NSURL(PBFAdditions) conformance hooks
// ---------------------------------------------------------------------------
static BOOL (*orig_resconform)(id, SEL, NSDictionary *, NSError **);
static BOOL hook_resconform(id self, SEL _cmd, NSDictionary *expected, NSError **errp)
{
    NSError *e = nil;
    NSError **p = errp ? errp : &e;
    BOOL ok = orig_resconform(self, _cmd, expected, p);
    if (ok) {
        static int okshown = 0;
        if (okshown < 12) {
            okshown++;
            pblog("resconform OK url=%s", [[self description] UTF8String]);
        }
        return YES;
    }
    BOOL reachable = [[NSFileManager defaultManager] fileExistsAtPath:[self path]];
    pblog("resconform FAIL url=%s reachable=%d err=%s expected=%s", [[self description] UTF8String],
          reachable, errstr(*p), [[expected description] UTF8String]);
    for (id key in expected) {
        id val = nil;
        NSError *ke = nil;
        BOOL got = [self getResourceValue:&val forKey:key error:&ke];
        pblog("  key=%s got=%d val=%s valcls=%s err=%s", [[key description] UTF8String], got,
              val ? [[val description] UTF8String] : "(nil)",
              val ? object_getClassName(val) : "(nil)", errstr(ke));
    }
    if (reachable) {
        if (errp) *errp = nil;
        pblog("resconform OVERRIDE YES url=%s", [[self description] UTF8String]);
        return YES;
    }
    return NO;
}

static BOOL (*orig_attrconform)(id, SEL, NSDictionary *, NSError **);
static BOOL hook_attrconform(id self, SEL _cmd, NSDictionary *expected, NSError **errp)
{
    NSError *e = nil;
    NSError **p = errp ? errp : &e;
    BOOL ok = orig_attrconform(self, _cmd, expected, p);
    if (ok) return YES;
    BOOL reachable = [[NSFileManager defaultManager] fileExistsAtPath:[self path]];
    pblog("attrconform FAIL url=%s reachable=%d err=%s expected=%s", [[self description] UTF8String],
          reachable, errstr(*p), [[expected description] UTF8String]);
    if (reachable) {
        if (errp) *errp = nil;
        pblog("attrconform OVERRIDE YES url=%s", [[self description] UTF8String]);
        return YES;
    }
    return NO;
}

// ---------------------------------------------------------------------------
// PBFPosterExtensionDataStoreXPCServiceGlue hooks
// ---------------------------------------------------------------------------
static NSURL *(*orig_baseurl)(id, SEL);
static NSURL *hook_baseurl(id self, SEL _cmd)
{
    NSURL *u = orig_baseurl ? orig_baseurl(self, _cmd) : nil;
    static int shown = 0;
    if (shown < 4) { shown++; pblog("baseDataStoreURL=%s", [[u description] UTF8String]); }
    return u;
}

static id (*orig_lockds)(id, SEL, NSError **);
static id hook_lockds(id self, SEL _cmd, NSError **errp)
{
    NSError *e = nil;
    NSError **p = errp ? errp : &e;
    id r = orig_lockds(self, _cmd, p);
    static int shown = 0;
    if (shown < 12 || r == nil || *p != nil) {
        if (shown < 40) shown++;
        pblog("lock_dataStoreWithError -> obj=%p cls=%s err=%s", r,
              r ? object_getClassName(r) : "(nil)", errstr(*p));
    }
    return r;
}

static BOOL (*orig_glue_mig)(id, SEL, NSURL *, BOOL, NSError **);
static BOOL hook_glue_mig(id self, SEL _cmd, NSURL *url, BOOL force, NSError **errp)
{
    NSError *e = nil;
    NSError **p = errp ? errp : &e;
    BOOL r = orig_glue_mig(self, _cmd, url, force, p);
    pblog("glue performNecessaryMigrations url=%s force=%d -> %d err=%s",
          [[url description] UTF8String], force, r, errstr(*p));
    return r;
}

// ---------------------------------------------------------------------------
// PBFPosterExtensionDataStoreMigrator hooks
// ---------------------------------------------------------------------------
static NSUInteger (*orig_migrate)(id, SEL, NSError **);
static NSUInteger hook_migrate(id self, SEL _cmd, NSError **errp)
{
    NSError *e = nil;
    NSError **p = errp ? errp : &e;
    NSUInteger r = orig_migrate(self, _cmd, p);
    pblog("migrateDataStoreToCurrentVersion -> %lu err=%s", (unsigned long)r, errstr(*p));
    return r;
}

static BOOL (*orig_bundle_mig)(id, SEL, NSError **);
static BOOL hook_bundle_mig(id self, SEL _cmd, NSError **errp)
{
    NSError *e = nil;
    NSError **p = errp ? errp : &e;
    BOOL r = orig_bundle_mig(self, _cmd, p);
    pblog("performPosterBundleIdentifierMigrationIfNeeded -> %d err=%s", r, errstr(*p));
    return r;
}

static BOOL (*orig_validate)(id, SEL, NSError **);
static BOOL hook_validate(id self, SEL _cmd, NSError **errp)
{
    NSError *e = nil;
    NSError **p = errp ? errp : &e;
    BOOL r = orig_validate(self, _cmd, p);
    pblog("validateDataStoreIntegrity -> %d err=%s", r, errstr(*p));
    return r;
}

// ---------------------------------------------------------------------------
// PBFPosterExtensionDataStoreSQLiteDatabase hook
// ---------------------------------------------------------------------------
static BOOL (*orig_dbvalidate)(id, SEL, NSError **);
static BOOL hook_dbvalidate(id self, SEL _cmd, NSError **errp)
{
    NSError *e = nil;
    NSError **p = errp ? errp : &e;
    BOOL r = orig_dbvalidate(self, _cmd, p);
    pblog("SQLiteDatabase validateDatabaseWithError -> %d err=%s", r, errstr(*p));
    return r;
}

static id (*orig_sqlinit)(id, SEL, NSURL *, NSUInteger, NSError **);
static id hook_sqlinit(id self, SEL _cmd, NSURL *url, NSUInteger opts, NSError **errp)
{
    NSError *e = nil;
    NSError **p = errp ? errp : &e;
    id r = orig_sqlinit(self, _cmd, url, opts, p);
    pblog("SQLiteDatabase init url=%s opts=%lu -> obj=%p cls=%s err=%s",
          [[url description] UTF8String], (unsigned long)opts, r,
          r ? object_getClassName(r) : "(nil)", errstr(*p));
    return r;
}

// ---------------------------------------------------------------------------
// Native wallpaper: PBFWallpaperKitBridge + PaperBoardUI legacy config
// ---------------------------------------------------------------------------
static NSString *(*orig_defaultWallpaperId)(id, SEL);
static NSString *hook_defaultWallpaperId(id self, SEL _cmd)
{
    NSString *r = orig_defaultWallpaperId ? orig_defaultWallpaperId(self, _cmd) : nil;
    pblog("wallpaperKitBridge defaultWallpaperIdentifier -> %s", objstr(r));
    if (r.length == 0) {
        pblog("wallpaperKitBridge defaultWallpaperIdentifier empty; fallback to 7565");
        return @"7565";
    }
    return r;
}

static BOOL (*orig_shouldInstallHero)(id, SEL);
static BOOL hook_shouldInstallHero(id self, SEL _cmd)
{
    BOOL r = orig_shouldInstallHero ? orig_shouldInstallHero(self, _cmd) : NO;
    pblog("wallpaperKitBridge shouldInstallHeroPosterAsDefaultLockScreenWallpaper orig=%d -> force YES", r);
    return YES;
}

static id (*orig_lockcfg)(id, SEL, NSUInteger);
static id hook_lockcfg(id self, SEL _cmd, NSUInteger types)
{
    id r = orig_lockcfg ? orig_lockcfg(self, _cmd, types) : nil;
    NSInteger wt = -1;
    if (r != nil) {
        SEL wsel = sel_registerName("wallpaperType");
        if ([r respondsToSelector:wsel]) {
            wt = ((NSInteger (*)(id, SEL))objc_msgSend)(r, wsel);
        }
    }
    pblog("PBUIWallpaperConfigurationManager lockScreenConfig types=%lu -> obj=%p cls=%s wallpaperType=%ld desc=%s",
          (unsigned long)types, r, r ? object_getClassName(r) : "(nil)", (long)wt, objstr(r));
    return r;
}

// ---------------------------------------------------------------------------
// Native wallpaper: PBFInitialPosterHelper + PBFPosterRoleCoordinator
// ---------------------------------------------------------------------------
static id (*orig_initposters)(id, SEL, id, id);
static id hook_initposters(id self, SEL _cmd, id provider, id role)
{
    pblog("PBFInitialPosterHelper initialPosters role=%s provider=%p", objstr(role), provider);
    id r = orig_initposters ? orig_initposters(self, _cmd, provider, role) : nil;
    unsigned long n = 0;
    if (r != nil && [r respondsToSelector:@selector(count)]) {
        n = (unsigned long)[(NSArray *)r count];
    }
    pblog("PBFInitialPosterHelper initialPosters -> obj=%p cls=%s count=%lu",
          r, r ? object_getClassName(r) : "(nil)", n);
    if (r != nil && [r isKindOfClass:[NSArray class]]) {
        for (id item in (NSArray *)r) {
            pblog("  initialPoster item cls=%s desc=%s", object_getClassName(item), objstr(item));
        }
    }
    return r;
}

static BOOL (*orig_finalize)(id, SEL, id, id *, NSError **);
static BOOL hook_finalize(id self, SEL _cmd, id handler, id *outEvents, NSError **errp)
{
    id role = nil;
    SEL rsel = sel_registerName("role");
    if ([self respondsToSelector:rsel]) {
        role = ((id (*)(id, SEL))objc_msgSend)(self, rsel);
    }
    NSError *e = nil;
    NSError **p = errp ? errp : &e;
    BOOL r = orig_finalize ? orig_finalize(self, _cmd, handler, outEvents, p) : NO;
    pblog("PBFPosterRoleCoordinator finalize role=%s -> %d events=%p err=%s",
          objstr(role), r, outEvents ? (void *)(*outEvents) : NULL, errstr(*p));
    return r;
}

__attribute__((constructor))
static void pbfix_init(void)
{
    @autoreleasepool {
        pblog("ctor pbfix v1/v2 pid=%d", (int)getpid());
        Class nsurl = objc_getClass("NSURL");
        swizzle(nsurl, "pbf_URLIsReachableAndConformToResourceValues:error:", (IMP)hook_resconform, (IMP *)&orig_resconform);
        swizzle(nsurl, "pbf_URLIsReachableAndConformsToAttributeValues:error:", (IMP)hook_attrconform, (IMP *)&orig_attrconform);
        Class glue = objc_getClass("PBFPosterExtensionDataStoreXPCServiceGlue");
        swizzle(glue, "_baseDataStoreURL:", (IMP)hook_baseurl, (IMP *)&orig_baseurl);
        swizzle(glue, "_lock_dataStoreWithError:", (IMP)hook_lockds, (IMP *)&orig_lockds);
        swizzle(glue, "_lock_performNecessaryMigrationsForDataStoreAtURL:shouldForce:error:", (IMP)hook_glue_mig, (IMP *)&orig_glue_mig);
        Class mig = objc_getClass("PBFPosterExtensionDataStoreMigrator");
        swizzle(mig, "migrateDataStoreToCurrentVersion:", (IMP)hook_migrate, (IMP *)&orig_migrate);
        swizzle(mig, "performPosterBundleIdentifierMigrationIfNeeded:", (IMP)hook_bundle_mig, (IMP *)&orig_bundle_mig);
        swizzle(mig, "validateDataStoreIntegrity:", (IMP)hook_validate, (IMP *)&orig_validate);
        Class db = objc_getClass("PBFPosterExtensionDataStoreSQLiteDatabase");
        swizzle(db, "initWithURL:options:error:", (IMP)hook_sqlinit, (IMP *)&orig_sqlinit);
        swizzle(db, "validateDatabaseWithError:", (IMP)hook_dbvalidate, (IMP *)&orig_dbvalidate);
        Class wk = objc_getClass("PBFWallpaperKitBridge");
        swizzle(wk, "defaultWallpaperIdentifier", (IMP)hook_defaultWallpaperId, (IMP *)&orig_defaultWallpaperId);
        swizzle(wk, "shouldInstallHeroPosterAsDefaultLockScreenWallpaper", (IMP)hook_shouldInstallHero, (IMP *)&orig_shouldInstallHero);
        Class wcm = objc_getClass("PBUIWallpaperConfigurationManager");
        swizzle(wcm, "lockScreenWallpaperConfigurationIncludingValuesForTypes:", (IMP)hook_lockcfg, (IMP *)&orig_lockcfg);
        Class iph = objc_getClass("PBFInitialPosterHelper");
        swizzle_class(iph, "initialPosterConfigurationsWithModelCoordinatorProvider:role:", (IMP)hook_initposters, (IMP *)&orig_initposters);
        Class rc = objc_getClass("PBFPosterRoleCoordinator");
        swizzle(rc, "finalizeChangesWithChangeHandler:outEvents:error:", (IMP)hook_finalize, (IMP *)&orig_finalize);
        pblog("ctor done");
    }
}
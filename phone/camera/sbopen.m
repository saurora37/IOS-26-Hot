/*
 * libsbopen.dylib: injected into SpringBoard to diagnose and drive
 * Camera.app launch through FrontBoard / LaunchServices.
 */
#import <Foundation/Foundation.h>
#import <objc/runtime.h>
#import <objc/message.h>
#import <dispatch/dispatch.h>
#import <dlfcn.h>
#import <fcntl.h>
#import <stdarg.h>
#import <stdio.h>
#import <string.h>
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
	fd = open("/private/var/local/sbopen.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
	if (fd >= 0) {
		dprintf(fd, "sbopen[%d]: %s\n", getpid(), buf);
		fsync(fd);
		close(fd);
	}
}

static void
log_methods(const char *clsname, const char *filter)
{
	Class cls = objc_getClass(clsname);
	if (cls == Nil) {
		sblog("class %s missing", clsname);
		return;
	}
	unsigned int count = 0;
	Method *ms = class_copyMethodList(cls, &count);
	sblog("methods %s count=%u filter=%s", clsname, count, filter ? filter : "*");
	for (unsigned int i = 0; i < count; i++) {
		const char *n = sel_getName(method_getName(ms[i]));
		if (filter == NULL || strstr(n, filter) != NULL)
			sblog("  %s %s", class_isMetaClass(cls) ? "+" : "-", n);
	}
	free(ms);
}

static id
call0(id obj, const char *sel)
{
	SEL s = sel_registerName(sel);
	if (obj == nil || ![obj respondsToSelector:s])
		return nil;
	return ((id (*)(id, SEL))objc_msgSend)(obj, s);
}

static id
call1(id obj, const char *sel, id arg)
{
	SEL s = sel_registerName(sel);
	if (obj == nil || ![obj respondsToSelector:s])
		return nil;
	return ((id (*)(id, SEL, id))objc_msgSend)(obj, s, arg);
}

static void
log_proxy(const char *tag, id p)
{
	if (p == nil) {
		sblog("%s proxy=nil", tag);
		return;
	}
	sblog("%s proxy=%p class=%s", tag, p, class_getName(object_getClass(p)));
	id v = call0(p, "bundleIdentifier");
	sblog("%s bundleIdentifier=%s", tag, v ? [[v description] UTF8String] : "(nil)");
	v = call0(p, "applicationType");
	sblog("%s applicationType=%s", tag, v ? [[v description] UTF8String] : "(nil)");
	v = call0(p, "bundleURL");
	sblog("%s bundleURL=%s", tag, v ? [[v description] UTF8String] : "(nil)");
	v = call0(p, "bundleVersion");
	sblog("%s bundleVersion=%s", tag, v ? [[v description] UTF8String] : "(nil)");
	for (const char *m = "isPlaceholder"; m != NULL; m = strcmp(m, "isPlaceholder") == 0 ? "isAdHocCodeSigned" :
	    strcmp(m, "isAdHocCodeSigned") == 0 ? "isLaunchProhibited" :
	    strcmp(m, "isLaunchProhibited") == 0 ? "isDeletable" :
	    strcmp(m, "isDeletable") == 0 ? "isInstalled" : NULL) {
		SEL s = sel_registerName(m);
		if ([p respondsToSelector:s])
			sblog("%s %s=%d", tag, m, ((BOOL (*)(id, SEL))objc_msgSend)(p, s));
	}
}

static void
diagnose_apps(void)
{
	@autoreleasepool {
		Class wsClass = objc_getClass("LSApplicationWorkspace");
		sblog("diag LSApplicationWorkspace=%p", wsClass);
		id ws = call0((id)wsClass, "defaultWorkspace");
		sblog("diag workspace=%p", ws);
		id arr = call0(ws, "allInstalledApplications");
		if ([arr isKindOfClass:[NSArray class]]) {
			NSArray *a = arr;
			sblog("diag allInstalledApplications count=%lu", (unsigned long)a.count);
			unsigned long cam = NSNotFound, pref = NSNotFound, shown = 0;
			for (unsigned long i = 0; i < a.count; i++) {
				id bid = call0(a[i], "bundleIdentifier");
				if (![bid isKindOfClass:[NSString class]])
					continue;
				if (shown < 8) {
					sblog("diag installed[%lu]=%s", i, [bid UTF8String]);
					shown++;
				}
				if ([bid isEqualToString:@"com.apple.camera"])
					cam = i;
				if ([bid isEqualToString:@"com.apple.Preferences"])
					pref = i;
			}
			sblog("diag installed camera_idx=%ld pref_idx=%ld", (long)cam, (long)pref);
		} else {
			sblog("diag allInstalledApplications=%p", arr);
		}
		id installed = call1(ws, "applicationIsInstalled:", @"com.apple.camera");
		sblog("diag applicationIsInstalled:camera -> %p", installed);
		id installed2 = call1(ws, "applicationIsInstalled:", @"com.apple.Preferences");
		sblog("diag applicationIsInstalled:Preferences -> %p", installed2);
		id appObj = call1(ws, "applicationForBundleIdentifier:", @"com.apple.camera");
		sblog("diag ws applicationForBundleIdentifier:camera=%p", appObj);
		log_proxy("diag ws-camera", appObj);

		Class proxyClass = objc_getClass("LSApplicationProxy");
		sblog("diag LSApplicationProxy=%p", proxyClass);
		if (proxyClass != Nil) {
			SEL s = sel_registerName("applicationProxyForIdentifier:");
			Class meta = object_getClass((id)proxyClass);
			if (class_respondsToSelector(meta, s)) {
				id p = ((id (*)(id, SEL, id))objc_msgSend)((id)proxyClass, s, @"com.apple.camera");
				log_proxy("diag proxy-camera", p);
				id p2 = ((id (*)(id, SEL, id))objc_msgSend)((id)proxyClass, s, @"com.apple.Preferences");
				log_proxy("diag proxy-preferences", p2);
			} else {
				sblog("diag LSApplicationProxy class method applicationProxyForIdentifier: missing");
			}
		}

		Class sbc = objc_getClass("SBApplicationController");
		sblog("diag SBApplicationController=%p", sbc);
		id ctrl = call0((id)sbc, "sharedInstance");
		sblog("diag SBApplicationController sharedInstance=%p", ctrl);
		id sbapp = call1(ctrl, "applicationWithBundleIdentifier:", @"com.apple.camera");
		sblog("diag SBApp camera=%p class=%s", sbapp, sbapp ? class_getName(object_getClass(sbapp)) : "(null)");
		id sbpref = call1(ctrl, "applicationWithBundleIdentifier:", @"com.apple.Preferences");
		sblog("diag SBApp Preferences=%p class=%s", sbpref, sbpref ? class_getName(object_getClass(sbpref)) : "(null)");
	}
}

static void
try_fbs(NSString *bid, const char *tag, void (^done)(int))
{
	Class svcClass = objc_getClass("FBSOpenApplicationService");
	Class optClass = objc_getClass("FBSOpenApplicationOptions");
	sblog("FBS %s svcClass=%p optClass=%p", tag, svcClass, optClass);
	if (svcClass == Nil)
		return;
	id svc = call0((id)svcClass, "serviceWithDefaultShellEndpoint");
	sblog("FBS %s service=%p", tag, svc);
	if (svc == nil)
		return;
	id opts = nil;
	if (optClass != Nil) {
		SEL os = sel_registerName("optionsWithDictionary:");
		if (class_respondsToSelector(object_getClass((id)optClass), os))
			opts = ((id (*)(id, SEL, id))objc_msgSend)((id)optClass, os, @{});
	}
	sblog("FBS %s options=%p bid=%s", tag, opts, [bid UTF8String]);
	void (^completion)(id) = [^(id err) {
		NSString *d = err ? [err description] : @"(nil)";
		sblog("FBS %s completion err=%s", tag, [d UTF8String]);
		if (err != nil) {
			@try {
				sblog("FBS %s domain=%s code=%ld", tag,
				    [[err domain] UTF8String], (long)[err code]);
				sblog("FBS %s userInfo=%s", tag,
				    [[[err userInfo] description] UTF8String]);
			} @catch (id e) {
				sblog("FBS %s error introspection failed", tag);
			}
		}
		if (done)
			done(err == nil ? 0 : 1);
	} copy];
	SEL sel = sel_registerName("openApplication:withOptions:completion:");
	sblog("FBS %s calling %s", tag, sel_getName(sel));
	((void (*)(id, SEL, id, id, id))objc_msgSend)(svc, sel, bid, opts, completion);
}

static void
try_sbs_launch(NSString *bid, const char *tag)
{
	void *h = dlopen("/System/Library/PrivateFrameworks/SpringBoardServices.framework/SpringBoardServices", RTLD_NOW);
	typedef int (*sbs_launch_fn)(CFStringRef identifier, Boolean suspended);
	sbs_launch_fn fn = (sbs_launch_fn)dlsym(h != NULL ? h : RTLD_DEFAULT, "SBSLaunchApplicationWithIdentifier");
	sblog("SBS %s fn=%p", tag, fn);
	if (fn != NULL) {
		int rc = fn((__bridge CFStringRef)bid, false);
		sblog("SBS %s %s rc=%d", tag, [bid UTF8String], rc);
	}
}

__attribute__((constructor)) static void
sbopen_init(void)
{
	sblog("ctor pid=%d", getpid());
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(25 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			log_methods("LSApplicationWorkspace", "open");
			log_methods("FBSOpenApplicationService", "open");
			log_methods("FBSOpenApplicationOptions", "option");
			log_methods("SBApplicationController", "application");
			diagnose_apps();
			try_fbs(@"com.apple.Preferences", "settings", ^(int failed) {
				sblog("FBS settings result failed=%d", failed);
			});
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(40 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			sblog("opening camera via FBS");
			try_fbs(@"com.apple.camera", "camera", ^(int failed) {
				sblog("FBS camera result failed=%d", failed);
			});
		}
	});
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(60 * NSEC_PER_SEC)),
	    dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		@autoreleasepool {
			try_sbs_launch(@"com.apple.camera", "camera");
		}
	});
}

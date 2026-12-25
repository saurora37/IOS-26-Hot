/*
 * vibtest: raphael system haptics diagnostic.
 * Runs from launchd after boot, writes /private/var/local/vibtest.log.
 * 1) waits for the kernel "vibrator" IOKit service and sends it a 30 ms click
 * 2) plays kSystemSoundID_Vibrate (4095) through AudioToolbox -> FigVibrator
 * 3) plays AudioServicesPlaySystemSoundWithVibration pattern (private API)
 */
#include <CoreFoundation/CoreFoundation.h>
#include <AudioToolbox/AudioToolbox.h>
#include <IOKit/IOKitLib.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef void (*vib_play_fn)(SystemSoundID, const void *, CFDictionaryRef);
typedef kern_return_t (*set_props_fn)(io_registry_entry_t, CFTypeRef);

static FILE *lg;
static void
say(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	if (lg) { vfprintf(lg, fmt, ap); fflush(lg); }
	va_end(ap);
}

static int tick;
static void
done_cb(SystemSoundID sid, void *ctx)
{
	(void)sid;
	*(int *)ctx = 1;
	say("VIBTEST callback sid done\n");
}

static CFDictionaryRef
make_pattern(int on_ms, int off_ms)
{
	SInt32 level = 65536;
	CFNumberRef in = CFNumberCreate(NULL, kCFNumberSInt32Type, &level);
	const void *ik[] = { CFSTR("intensity") };
	const void *iv[] = { in };
	CFDictionaryRef idict = CFDictionaryCreate(NULL, ik, iv, 1,
	    &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	int off = off_ms;
	CFNumberRef on_n = CFNumberCreate(NULL, kCFNumberIntType, &on_ms);
	CFNumberRef off_n = CFNumberCreate(NULL, kCFNumberIntType, &off);
	const void *pv[] = { idict, on_n, kCFBooleanFalse, off_n };
	CFArrayRef pat = CFArrayCreate(NULL, pv, 4, &kCFTypeArrayCallBacks);
	const void *k[] = { CFSTR("intensity"), CFSTR("hertz_millisecs"), CFSTR("repeat") };
	const void *v[] = { in, pat, kCFBooleanFalse };
	CFDictionaryRef d = CFDictionaryCreate(NULL, k, v, 3,
	    &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	CFRelease(pat); CFRelease(on_n); CFRelease(off_n); CFRelease(idict); CFRelease(in);
	return d;
}

static void
play_system_sound(void)
{
	int fired = 0;
	AudioServicesAddSystemSoundCompletion(4095, NULL, NULL, done_cb, &fired);
	say("VIBTEST play system sound 4095\n");
	AudioServicesPlaySystemSound(4095);
	for (int i = 0; i < 30 && !fired; i++)
		CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.1, false);
	say("VIBTEST system sound 4095 %s\n", fired ? "completed" : "no completion");
}

static void
play_legacy_pattern(vib_play_fn fn, CFDictionaryRef d)
{
	int fired = 0;
	AudioServicesAddSystemSoundCompletion(4095, NULL, NULL, done_cb, &fired);
	say("VIBTEST play legacy pattern 4095\n");
	fn(4095, NULL, d);
	for (int i = 0; i < 30 && !fired; i++)
		CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.1, false);
	say("VIBTEST legacy pattern %s\n", fired ? "completed" : "no completion");
}

int
main(int argc, char **argv)
{
	(void)argc; (void)argv;
	lg = fopen("/private/var/local/vibtest.log", "w");
	if (!lg) return 1;
	say("VIBTEST start pid=%d\n", getpid());
	set_props_fn set_props = (set_props_fn)dlsym(RTLD_DEFAULT, "IORegistryEntrySetCFProperties");
	vib_play_fn play_vib = (vib_play_fn)dlsym(RTLD_DEFAULT, "AudioServicesPlaySystemSoundWithVibration");
	say("VIBTEST syms setProps=%p playWithVib=%p\n", set_props, play_vib);

	io_service_t svc = IO_OBJECT_NULL;
	for (int i = 0; i < 45; i++) {
		svc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceNameMatching("vibrator"));
		if (svc != IO_OBJECT_NULL) break;
		sleep(1);
	}
	say("VIBTEST vibrator service=%u\n", (unsigned)svc);
	if (svc != IO_OBJECT_NULL && set_props != NULL) {
		CFDictionaryRef d = make_pattern(30, 100);
		kern_return_t kr = set_props(svc, d);
		say("VIBTEST direct 30ms click kr=0x%x\n", kr);
		CFRelease(d);
		sleep(1);
		d = make_pattern(180, 80);
		kr = set_props(svc, d);
		say("VIBTEST direct 180ms buzz kr=0x%x\n", kr);
		CFRelease(d);
		sleep(1);
		d = make_pattern(500, 100);
		kr = set_props(svc, d);
		say("VIBTEST direct 500ms start kr=0x%x\n", kr);
		usleep(120000);
		SInt32 zeroVal = 0;
		CFNumberRef zero = CFNumberCreate(NULL, kCFNumberIntType, &zeroVal);
		kr = set_props(svc, zero);
		say("VIBTEST direct stop kr=0x%x\n", kr);
		CFRelease(zero);
		CFRelease(d);
	} else if (svc == IO_OBJECT_NULL) {
		say("VIBTEST vibrator IOKit service missing\n");
	}
	if (svc != IO_OBJECT_NULL) {
		IOObjectRelease(svc);
	}
	sleep(2);
	play_system_sound();
	sleep(1);
	if (play_vib != NULL) {
		CFDictionaryRef d = make_pattern(20, 80);
		play_legacy_pattern(play_vib, d);
		CFRelease(d);
	} else {
		say("VIBTEST legacy pattern API unavailable\n");
	}
	say("VIBTEST done\n");
	fclose(lg);
	return 0;
}
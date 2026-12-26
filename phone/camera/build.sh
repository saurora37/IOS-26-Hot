#!/bin/sh
# Build the raphael camera userland stack for iOS arm64 into phone/camera/out:
#   camera_test            /dev/hakios-camera raw frame reader (upstream cam=5 interface)
#   camera_avtest          AVFoundation video-device probe
#   heic_probe             ImageIO HEIC decode / wallpaper probe
#   libhakios.media.dylib  mediaserverd H10ISP capture-device shim
# Sources come from yfl520/hackios-raphael (same SM8150 raphael board), pinned to
# the commit whose kernel camera driver matches xnu/patches-26/0342.
set -e
cd "$(dirname "$0")"
if [ -f camera_session.b64 ]; then
	openssl base64 -d -A -in camera_session.b64 -out camera_session.m
fi
ROOT=$(cd ../.. && pwd)
CC="$ROOT/work/userland/bin/ios-cc"
UPSTREAM=56b4ec4368e3cdfc2131592796d379806f52b82d
BASE="https://raw.githubusercontent.com/yfl520/hackios-raphael/$UPSTREAM/userland/src"
mkdir -p src out
for f in camera_test.c camera_isp.c camera_isp.h hakios.camera.h camera_avtest.m camera_device.c camera_prefetch.h inject_media.c; do
	if [ ! -s "src/$f" ]; then
		curl -fsSL --retry 3 --max-time 60 -o "src/$f" "$BASE/$f"
	fi
done
for f in src/*.c src/*.h src/*.m; do
	[ -f "$f" ] || continue
	tr -d '\r' < "$f" > "$f.tmp" && mv "$f.tmp" "$f"
done
apply_patch() {
	if ! git apply --verbose "$1"; then
		echo "patch failed: $1"
		wc -c src/camera_device.c src/inject_media.c 2>/dev/null || true
		git apply --check --verbose "$1" || true
		return 1
	fi
}
if [ -f ios26-inject-media.patch ] && ! grep -q "initWithDefaultDeviceCreateFunction" src/inject_media.c; then
	apply_patch ios26-inject-media.patch
fi
if [ -f ios26-inject-media-probes.patch.gz.b64 ] && ! grep -q 'short_description' src/inject_media.c; then
	openssl base64 -d -A -in ios26-inject-media-probes.patch.gz.b64 | gzip -dc > ios26-inject-media-probes.patch
	git apply --unidiff-zero --verbose ios26-inject-media-probes.patch
fi
if [ -f ios26-inject-media-status.patch.gz.b64 ] && ! grep -q 'shim-317' src/inject_media.c; then
	openssl base64 -d -A -in ios26-inject-media-status.patch.gz.b64 | gzip -dc > ios26-inject-media-status.patch
	git apply --unidiff-zero --verbose ios26-inject-media-status.patch
fi
if [ -f ios26-camera-device.patch ] && ! grep -q 'say_once("stream: read"' src/camera_device.c; then
	apply_patch ios26-camera-device.patch
fi
if [ -f ios26-format-fix.patch ] && ! grep -q 'SIFRBinningFactor' src/camera_device.c; then
	apply_patch ios26-format-fix.patch
fi
if [ -f ios26-colorinfo.patch ] && ! grep -q 'CFDictionarySetValue(all, name, one)' src/camera_device.c; then
	apply_patch ios26-colorinfo.patch
fi
echo "=== camera colorinfo diagnostics ==="
grep -n 'CFDictionarySetValue(all, name, one)' src/camera_device.c | head -5 || true
if ! grep -q 'CFDictionarySetValue(all, name, one)' src/camera_device.c; then
	echo "ios26-colorinfo patch missing after apply"
	exit 1
fi
if [ -f ios26-colorprobe.patch ] && ! grep -q 'probe verifyCS' src/inject_media.c; then
	apply_patch ios26-colorprobe.patch
fi
if [ -f ios26-colorbypass.patch ] && ! grep -q 'probe verifyAll bypass' src/inject_media.c; then
	apply_patch ios26-colorbypass.patch
fi
if [ -f ios26-srcstartfix.patch ] && ! grep -q 'errcode=' src/inject_media.c; then
	apply_patch ios26-srcstartfix.patch
fi
if [ -f ios26-front-as-back.patch ] && ! grep -q 'raphael_front_as_back' src/camera_device.c; then
	apply_patch ios26-front-as-back.patch
fi
if [ -f ios26-block-handler.patch ] && ! grep -q '_Block_copy' src/camera_device.c; then
	apply_patch ios26-block-handler.patch
fi
# shim-343: metadataSinkOutput hook can receive nil self; guard before dereferencing
perl -0pi -e 's/(hook_preview_metadata_sink_output\(id self, SEL selector\)\n\{\n    static unsigned said;\n    id value;\n    unsigned idx = 0;\n)/$1    if (self == NULL) return nil;\n/' src/inject_media.c
grep -q 'if (self == NULL) return nil;' src/inject_media.c || { echo 'metadataSinkOutput nil guard missing'; exit 1; }
# shim-344: skip duplicate output connection instead of throwing already-has-consumer
cat > fix_344.py <<'PYEOF'
p = 'src/inject_media.c'
s = open(p, 'r').read()
marker = 'if (output == NULL || input == NULL) {'
anchor = 'static BOOL\nbwgraph_connect('
if 'connect skipped duplicate output' not in s:
    i = s.index(anchor)
    j = s.index(marker, i)
    guard = '\tif (output != NULL && *(id *)((char *)output + 0x10) != NULL) {\n\t\tsay("hakios: mediaserverd: BWGraph connect skipped duplicate output=%p consumer=%p\\n", output, *(id *)((char *)output + 0x10));\n\t\treturn YES;\n\t}\n'
    s = s[:j] + guard + s[j:]
    open(p, 'w').write(s)
PYEOF
python3 fix_344.py
rm -f fix_344.py
grep -q 'connect skipped duplicate output' src/inject_media.c || { echo 'shim-344 guard missing'; exit 1; }
# shim-345: fall back to source node videoCaptureOutput when dict is nil (selfie source pipeline)
cat > fix_345.py <<'PYEOF'
p = 'src/inject_media.c'
s = open(p, 'r').read()
anchor = 'hooked_next_video_output(id self, int device_type)'
marker = '    if (value == nil) {\n        return nil;\n    }'
if 'nextVideo fallback source videoCaptureOutput' not in s:
    i = s.index(anchor)
    j = s.index(marker, i)
    block = '''    if (value == nil) {
        id source = *(id *)((char *)self + 0x48);
        if (source != NULL) {
            id src_out = ((id (*)(id, SEL))objc_msgSend)(source, sel_registerName("videoCaptureOutput"));
            if (src_out != nil) {
                say("hakios: mediaserverd: probe nextVideo fallback source videoCaptureOutput=%p dev=%d\\n", src_out, device_type);
                return src_out;
            }
        }
        return nil;
    }'''
    s = s[:j] + block + s[j + len(marker):]
    open(p, 'w').write(s)
PYEOF
python3 fix_345.py
rm -f fix_345.py
grep -q 'nextVideo fallback source videoCaptureOutput' src/inject_media.c || { echo 'shim-345 fallback missing'; exit 1; }
# shim-346: reuse an unconsumed source node output when the first videoCaptureOutput is already consumed (movie pipeline)
cat > fix_346.py <<'PYEOF'
p = 'src/inject_media.c'
s = open(p, 'r').read()
anchor = 'static id\nhooked_next_video_output(id self, int device_type)'
helper = '''static id
find_spare_source_output(id self, id current)
{
    id source = *(id *)((char *)self + 0x48);
    id outputs;
    CFIndex n, i;

    if (source == NULL) {
        return nil;
    }
    outputs = ((id (*)(id, SEL))objc_msgSend)(source, sel_registerName("outputs"));
    if (outputs == NULL || CFGetTypeID((CFTypeRef)outputs) != CFArrayGetTypeID()) {
        say("hakios: mediaserverd: probe source outputs missing class=%s\\n",
            outputs != NULL ? object_getClassName(outputs) : "(null)");
        return nil;
    }
    n = CFArrayGetCount((CFArrayRef)outputs);
    say("hakios: mediaserverd: probe source outputs count=%ld current=%p\\n", (long)n, current);
    for (i = 0; i < n && i < 16; i++) {
        id o = (id)CFArrayGetValueAtIndex((CFArrayRef)outputs, i);
        id oc = bwoutput_consumer(o);
        say("hakios: mediaserverd: probe   srcout[%ld] output=%p class=%s consumer=%p\\n", (long)i, o,
            o != NULL ? object_getClassName(o) : "(null)", oc);
        if (o != NULL && o != current && oc == NULL) {
            return o;
        }
    }
    return nil;
}

'''
tail_old = '        if (spare != nil) {\n            say("hakios: mediaserverd: probe nextVideo dev=%d returns spare fanout output=%p instead of %p caller=%#lx\\n",\n                device_type, spare, output, (unsigned long)((uintptr_t)__builtin_return_address(0) - slide));\n            return spare;\n        }\n        return output;'
tail_new = '        if (spare != nil) {\n            say("hakios: mediaserverd: probe nextVideo dev=%d returns spare fanout output=%p instead of %p caller=%#lx\\n",\n                device_type, spare, output, (unsigned long)((uintptr_t)__builtin_return_address(0) - slide));\n            return spare;\n        }\n        if (bwoutput_consumer(output) != NULL) {\n            spare = find_spare_source_output(self, output);\n            if (spare != nil) {\n                say("hakios: mediaserverd: probe nextVideo dev=%d returns spare source output=%p instead of %p caller=%#lx\\n",\n                    device_type, spare, output, (unsigned long)((uintptr_t)__builtin_return_address(0) - slide));\n                return spare;\n            }\n        }\n        return output;'
if 'find_spare_source_output' not in s:
    i = s.index(anchor)
    s = s[:i] + helper + s[i:]
    s = s.replace(tail_old, tail_new, 1)
    open(p, 'w').write(s)
PYEOF
python3 fix_346.py
rm -f fix_346.py
grep -q 'find_spare_source_output' src/inject_media.c || { echo 'shim-346 spare source missing'; exit 1; }
# shim-347/348/349: retry late category methods, hook shared nextVideo, log nil connects, protect previewOutput
python3 fix_347.py
python3 fix_348.py
python3 fix_349.py
python3 fix_350.py
python3 fix_351.py
python3 fix_352.py
python3 fix_353.py
python3 fix_354.py
# fix_355/356/357 were broken experiments (firstFrame deferral/audio skip/front swap);
# keep the clean 345g media baseline and add the still-image fix instead.
python3 fix_358.py
grep -q 'fix_358: saved still pool' src/camera_device.c || { echo 'fix_358 still pool fallback missing'; exit 1; }
python3 fix_359.py
grep -q 'fix_359: big picture out' src/inject_media.c || { echo 'fix_359 photo trace missing'; exit 1; }
grep -q 'fix_359: still metadata' src/camera_device.c || { echo 'fix_359 still metadata missing'; exit 1; }
python3 fix_360.py
grep -q 'fix_360: frames of the photograph' src/camera_device.c || { echo 'fix_360 still frames missing'; exit 1; }
python3 fix_361.py
grep -q 'fix_361: SensorID' src/camera_device.c || { echo 'fix_361 sensor id metadata missing'; exit 1; }
grep -q 'fix361_say_render' src/inject_media.c || { echo 'fix_361 BWUBNode probe missing'; exit 1; }
python3 fix_362.py
grep -q 'fix_362: BWUBNode bypass' src/inject_media.c || { echo 'fix_362 BWUBNode bypass missing'; exit 1; }
grep -q 'fix361_meteor_render' src/inject_media.c || { echo 'fix_362 meteor probe missing'; exit 1; }
python3 fix_363.py
python3 fix_364.py
grep -q 'fix364_delegate_sbuf' src/inject_media.c || { echo 'fix_364 encoder delegate hooks missing'; exit 1; }
grep -q 'fix364_ctrl_process' src/inject_media.c || { echo 'fix_364 controller hooks missing'; exit 1; }
grep -q 'fix363_say_attachments' src/inject_media.c || { echo 'fix_363 encoder diagnostics missing'; exit 1; }
grep -q 'fix363_encoder_error_original' src/inject_media.c || { echo 'fix_363 encoder error hook missing'; exit 1; }
grep -q 'fix_368: no stream settings' src/inject_media.c || { echo 'fix_368 stream settings fallback missing'; exit 1; }
grep -q 'fix_369: inputForStill' src/inject_media.c || { echo 'fix_369 inputForStill diagnostics missing'; exit 1; }
grep -q 'fix_370: manual input' src/inject_media.c || { echo 'fix_370 manual encoder input missing'; exit 1; }
grep -q 'fix_371: state=' src/inject_media.c || { echo 'fix_371 enqueue diagnostics missing'; exit 1; }
grep -q 'fix_372: bypass' src/inject_media.c || { echo 'fix_372 enqueue bypass missing'; exit 1; }
grep -q 'ensure_camera_foreground' sbopen_v49.m || { echo 'sbopen v45 foreground retry missing'; exit 1; }
grep -q 'sb_launch_camera_app' sbopen_v49.m || { echo 'sbopen v47 sblaunch missing'; exit 1; }
grep -q 'wake_screen' sbopen_v49.m || { echo 'sbopen v47 wake missing'; exit 1; }
grep -q 'sb_disable_global_idle' sbopen_v49.m || { echo 'sbopen v48 idle missing'; exit 1; }
grep -q 'LOCKCAM t15' sbopen_v49.m || { echo 'sbopen v48 lockcam missing'; exit 1; }
grep -q 'sbopen v49 state-probe+fbs' sbopen_v49.m || { echo 'sbopen v49 marker missing'; exit 1; }
grep -q 'SBIDLE acquire' sbopen_v49.m || { echo 'sbopen v49 probe missing'; exit 1; }
grep -q 'pbfix v1' pbfix.m || { echo 'pbfix marker missing'; exit 1; }
grep -q 'resconform FAIL' pbfix.m || { echo 'pbfix conformance probe missing'; exit 1; }
grep -q 'skipping PrimaryScaler' src/camera_device.c || { echo 'fix_354 fps skip missing'; exit 1; }
grep -q 'will retry on later image load' src/inject_media.c || { echo 'shim-347 retry missing'; exit 1; }
grep -q 'probe connect out=' src/inject_media.c || { echo 'shim-348 connect probe missing'; exit 1; }
grep -q 'spare source picks preview output' src/inject_media.c || { echo 'shim-350 preview spare pick missing'; exit 1; }
grep -q 'lookupPreview FALLBACK' src/inject_media.c || { echo 'shim-351 lookup fallback missing'; exit 1; }
grep -q 'MTLCreateSystemDefaultDevice fn=' src/inject_media.c || { echo 'shim-352 metal probe missing'; exit 1; }
grep -q 'capture audio source start failed' src/inject_media.c || { echo 'shim-353 audio source swallow missing'; exit 1; }
echo "=== inject_media probe diagnostics ==="
md5sum src/inject_media.c
grep -n 'shim-317\|bgStatus' src/inject_media.c | head -20 || true
if ! grep -q 'shim-317' src/inject_media.c || ! grep -q 'bgStatus' src/inject_media.c || ! grep -q 'probe verifyCS' src/inject_media.c || ! grep -q 'probe verifyAll bypass' src/inject_media.c || ! grep -q 'errcode=' src/inject_media.c; then
	echo "shim-317 probe patch missing after apply"
	exit 1
fi
"$CC" -O2 -Wall -Wextra -Wno-unused-parameter -Isrc -o out/camera_test src/camera_test.c src/camera_isp.c -lm
strip -x out/camera_test
codesign -f -s - out/camera_test
"$CC" -O2 -Wall -fobjc-arc -Isrc -framework Foundation -framework AVFoundation -framework CoreMedia -framework CoreVideo -o out/camera_avtest src/camera_avtest.m
strip -x out/camera_avtest
codesign -f -s - out/camera_avtest
"$CC" -O2 -Wall -fobjc-arc -Isrc -framework Foundation -framework AVFoundation -framework CoreMedia -framework CoreVideo -o out/camera_session camera_session.m
strip -x out/camera_session
codesign -f -s - out/camera_session
"$CC" -O2 -Wall -fobjc-arc -Isrc -framework Foundation -o out/open_camera open_camera.m
strip -x out/open_camera
codesign -f -s - out/open_camera
"$CC" -O2 -Wall -fobjc-arc -Isrc -framework Foundation -framework UIKit -framework AudioToolbox -dynamiclib -install_name /usr/local/lib/libsbopen.dylib -o out/libsbopen.dylib sbopen_v49.m
strip -x out/libsbopen.dylib
codesign -f -s - out/libsbopen.dylib
"$CC" -O2 -Wall -fobjc-arc -Isrc -framework Foundation -dynamiclib -install_name /usr/local/lib/libpbfix.dylib -o out/libpbfix.dylib pbfix.m
strip -x out/libpbfix.dylib
codesign -f -s - out/libpbfix.dylib
"$CC" -O2 -Wall -fobjc-arc -Isrc -framework Foundation -framework ImageIO -framework CoreGraphics -o out/heic_probe src/camera_heictest.m
strip -x out/heic_probe
codesign -f -s - out/heic_probe
"$CC" -O2 -Wall -dynamiclib -install_name /usr/local/lib/libhakios.media.dylib -Isrc \
	-framework CoreFoundation -framework CoreMedia -framework CoreVideo -framework IOSurface -lobjc \
	-o out/libhakios.media.dylib src/inject_media.c src/camera_device.c src/camera_isp.c -lm
strip -x out/libhakios.media.dylib
codesign -f -s - out/libhakios.media.dylib
ls -la out
# retry queue



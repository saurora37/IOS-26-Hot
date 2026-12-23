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
if [ -f ios26-inject-media-probes.patch.gz.b64 ]; then
	openssl base64 -d -A -in ios26-inject-media-probes.patch.gz.b64 | gzip -dc > ios26-inject-media-probes.patch
	git apply --unidiff-zero --verbose ios26-inject-media-probes.patch
fi
# shim-343: metadataSinkOutput hook can receive nil self; guard before dereferencing
perl -0pi -e 's/(hook_preview_metadata_sink_output\(id self, SEL selector\)\n\{\n    static unsigned said;\n    id value;\n    unsigned idx = 0;\n)/$1    if (self == NULL) return nil;\n/' src/inject_media.c
grep -q 'if (self == NULL) return nil;' src/inject_media.c || { echo 'metadataSinkOutput nil guard missing'; exit 1; }
if [ -f ios26-inject-media-status.patch.gz.b64 ]; then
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
"$CC" -O2 -Wall -fobjc-arc -Isrc -framework Foundation -framework UIKit -dynamiclib -install_name /usr/local/lib/libsbopen.dylib -o out/libsbopen.dylib sbopen.m
strip -x out/libsbopen.dylib
codesign -f -s - out/libsbopen.dylib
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

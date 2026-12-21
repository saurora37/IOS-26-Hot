#!/bin/sh
# Build adspd, hot-audiotest and hot_audio_probe for iOS arm64 into phone/adsp/out.
set -e
cd "$(dirname "$0")"
ROOT=$(cd ../.. && pwd)
CC="$ROOT/work/userland/bin/ios-cc"

# CI-only diagnostic payloads (gzip+base64): probe source + HAL logging patch.
if [ -f 0342-diag-probe.b64 ]; then
    python3 -c 'import base64,gzip; open("../audio/hot_audio_probe.c","wb").write(gzip.decompress(base64.b64decode(open("0342-diag-probe.b64","rb").read())))'
fi
if [ -f 0342-diag-hal.b64 ]; then
    python3 -c 'import base64,gzip; open("hal_debug_patch.py","wb").write(gzip.decompress(base64.b64decode(open("0342-diag-hal.b64","rb").read())))'
fi

# CI-only bootstrap: apply the raphael audio patch carried as base64 gzip.
if [ ! -f tfa9874.c ] && [ -f 0342-audio.patch.b64 ]; then
    python3 -c 'import base64,gzip,sys; sys.stdout.buffer.write(gzip.decompress(base64.b64decode(open("0342-audio.patch.b64","rb").read())))' > /tmp/0342-audio.patch
    (cd "$ROOT" && git apply --exclude=phone/adsp/build.sh /tmp/0342-audio.patch)
fi

# CI-only follow-up: gzip firmware loading + auto boot verification chime.
if [ -f 0342-audio-gz.patch.b64 ] && ! grep -q 'gzopen' adsp_hw.c; then
    python3 -c 'import base64,gzip,sys; sys.stdout.buffer.write(gzip.decompress(base64.b64decode(open("0342-audio-gz.patch.b64","rb").read())))' > /tmp/0342-audio-gz.patch
    (cd "$ROOT" && git apply /tmp/0342-audio-gz.patch)
fi

# CI-only follow-up: 48 kHz 32-bit TDM slots (64 BCLK/frame) on Q6AFE + TFA9874.
if [ -f 0342-audio-fmt.patch.b64 ] && ! grep -q 'tfa_format_bfs' tfa9874.c; then
    python3 -c 'import base64,gzip,sys; sys.stdout.buffer.write(gzip.decompress(base64.b64decode(open("0342-audio-fmt.patch.b64","rb").read())))' > /tmp/0342-audio-fmt.patch
    (cd "$ROOT" && git apply /tmp/0342-audio-fmt.patch)
fi

# CI-only follow-up: release TFA9874 DSP reset after clock init (vendor tfaRunStartDSP).
if [ -f 0342-audio-dsp.patch.b64 ] && ! grep -q 'DSP reset released' tfa9874.c; then
    python3 -c 'import base64,gzip,sys; sys.stdout.buffer.write(gzip.decompress(base64.b64decode(open("0342-audio-dsp.patch.b64","rb").read())))' > /tmp/0342-audio-dsp.patch
    (cd "$ROOT" && git apply /tmp/0342-audio-dsp.patch)
fi

# CI-only follow-up: raphael DT dai_mi2s3 rx-lines=1 => TFA playback on QUAT_MI2S SD0.
if [ -f 0342-audio-sdl.patch.b64 ] && ! grep -q 'AFE_PORT_I2S_SD0, 1, 32' adsp_q6.c; then
    python3 -c 'import base64,gzip,sys; sys.stdout.buffer.write(gzip.decompress(base64.b64decode(open("0342-audio-sdl.patch.b64","rb").read())))' > /tmp/0342-audio-sdl.patch
    (cd "$ROOT" && git apply /tmp/0342-audio-sdl.patch)
fi

# CI-only follow-up: NULL ASM POPP / ADM COPP topologies (avoid uncalibrated effect module crash).
if [ -f 0342-audio-nulltopo.patch.b64 ] && ! grep -q 'postproc_topo_id   = ASM_TOPOLOGY_NONE' adsp_q6.c; then
    python3 -c 'import base64,gzip,sys; sys.stdout.buffer.write(gzip.decompress(base64.b64decode(open("0342-audio-nulltopo.patch.b64","rb").read())))' > /tmp/0342-audio-nulltopo.patch
    (cd "$ROOT" && git apply /tmp/0342-audio-nulltopo.patch)
fi

# CI-only follow-up: TFA9874 TDMSSIZE=23 (24-bit sample in 32-bit slot) to remove distortion.
if [ -f 0342-audio-tdmssize.patch.b64 ] && ! grep -q 'TDMSSIZE=23' tfa9874.c; then
    python3 -c 'import base64,gzip,sys; sys.stdout.buffer.write(gzip.decompress(base64.b64decode(open("0342-audio-tdmssize.patch.b64","rb").read())))' > /tmp/0342-audio-tdmssize.patch
    (cd "$ROOT" && git apply /tmp/0342-audio-tdmssize.patch)
fi

# CI-only follow-up: shm ring priming/trim (avoid partial-period underrun crackle).
if [ -f 0342-audio-shmprim.patch.b64 ] && ! grep -q 'shm_primed' adsp_q6.c; then
    python3 -c 'import base64,gzip,sys; sys.stdout.buffer.write(gzip.decompress(base64.b64decode(open("0342-audio-shmprim.patch.b64","rb").read())))' > /tmp/0342-audio-shmprim.patch
    (cd "$ROOT" && git apply /tmp/0342-audio-shmprim.patch)
fi

# CI-only follow-up: keep deep shm cushion and resume after a 1-period underrun.
if [ -f 0342-audio-shmhold.patch.b64 ] && ! grep -q 'shm: underrun' adsp_q6.c; then
    python3 -c 'import base64,gzip,sys; sys.stdout.buffer.write(gzip.decompress(base64.b64decode(open("0342-audio-shmhold.patch.b64","rb").read())))' > /tmp/0342-audio-shmhold.patch
    (cd "$ROOT" && git apply /tmp/0342-audio-shmhold.patch)
fi

# CI-only follow-up: end-to-end 16-bit TDM (Q6AFE 16-bit slots @1.536 MHz + TFA 16-bit fields)
# and idle-aware ring drain (no stale partial-period underruns).
if [ -f 0342-audio-tdm16.patch.b64 ] && ! grep -q '1536000u' adsp_q6.c; then
    python3 -c 'import base64,gzip,sys; sys.stdout.buffer.write(gzip.decompress(base64.b64decode(open("0342-audio-tdm16.patch.b64","rb").read())))' > /tmp/0342-audio-tdm16.patch
    (cd "$ROOT" && git apply /tmp/0342-audio-tdm16.patch)
fi

# CI-only follow-up: HAL Speaker start_io prefill 6 periods of silence into shm ring.
if [ -f 0342-audio-halprime.patch.b64 ] && ! grep -q 'speaker prefill' ../audio/audio_plugin.c; then
    python3 -c 'import base64,gzip,sys; sys.stdout.buffer.write(gzip.decompress(base64.b64decode(open("0342-audio-halprime.patch.b64","rb").read())))' > /tmp/0342-audio-halprime.patch
    (cd "$ROOT" && git apply /tmp/0342-audio-halprime.patch)
fi

# CI-only follow-up: HAL host clock from CNTFRQ_EL0 (19.2 MHz, not mach 24 MHz)
# + publish HAL/Mach timebase diagnostics to adspd ring log.
if [ -f 0342-audio-halclk.patch.b64 ] && ! grep -q 'host_timebase_hz' ../audio/audio_plugin.c; then
    python3 -c 'import base64,gzip,sys; sys.stdout.buffer.write(gzip.decompress(base64.b64decode(open("0342-audio-halclk.patch.b64","rb").read())))' > /tmp/0342-audio-halclk.patch
    (cd "$ROOT" && git apply /tmp/0342-audio-halclk.patch)
fi

# CI-only follow-up: publish HAL WriteMix cadence diagnostics (cycle tpf, call gap, cycle count)
# into shm reserved[4..6] and log 500 ms shm/IO rates + audible underruns from adspd.
if [ -f 0342-audio-iodiag.patch.b64 ] && ! grep -q 'hal_io_cycles' ../audio/audio_plugin.c; then
    python3 -c 'import base64,gzip,sys; sys.stdout.buffer.write(gzip.decompress(base64.b64decode(open("0342-audio-iodiag.patch.b64","rb").read())))' > /tmp/0342-audio-iodiag.patch
    (cd "$ROOT" && git apply /tmp/0342-audio-iodiag.patch)
fi

# CI-only follow-up: zero timestamp period 1024 frames (one 21.33 ms IO buffer) instead of
# 16384 frames (341 ms) so CoreAudio's clock sync sees the 400-tick/frame slope every cycle.
if [ -f 0342-audio-ts1024.patch.b64 ] && ! grep -q 'TIMESTAMP_PERIOD    1024' ../audio/audio_plugin.c; then
    python3 -c 'import base64,gzip,sys; sys.stdout.buffer.write(gzip.decompress(base64.b64decode(open("0342-audio-ts1024.patch.b64","rb").read())))' > /tmp/0342-audio-ts1024.patch
    (cd "$ROOT" && git apply /tmp/0342-audio-ts1024.patch)
fi

rm -rf out
mkdir -p out

# 1. Userland SM8150 LPASS ADSP + Q6AFE/ADM/ASM + TFA9874 + Q6Voice daemon
"$CC" -O2 -Wall -Wextra -Wno-four-char-constants -Wno-unused-parameter \
    -Wl,-dead_strip \
    -o out/adspd adspd.c adsp_hw.c tfa9874.c adsp_glink.c adsp_q6.c -lz
strip -x out/adspd
codesign -f -s - --entitlements adspd-ents.plist out/adspd

# 2. End-to-end CoreAudio AudioQueue stereo chime & telemetry verifier
"$CC" -O2 -Wall -Wextra -Wno-unused-parameter -fobjc-arc \
    -framework Foundation -framework AudioToolbox -lobjc \
    -Wl,-dead_strip \
    -o out/hot-audiotest hot-audiotest.m
strip -x out/hot-audiotest
codesign -f -s - --entitlements adspd-ents.plist out/hot-audiotest

# 3. Tiny C AudioQueue probe for HAL -> shm verification
"$CC" -O2 -Wall -Wextra -Wno-unused-parameter \
    -framework AudioToolbox -framework CoreFoundation -lobjc \
    -Wl,-dead_strip \
    -o out/hot_audio_probe ../audio/hot_audio_probe.c
strip -x out/hot_audio_probe
codesign -f -s - --entitlements adspd-ents.plist out/hot_audio_probe

# 4. CoreAudio HAL plugin bundle (prefer repo source; apply debug logging patch)
python3 hal_debug_patch.py ../audio/audio_plugin.c
sh ../audio/build.sh
tar -C ../audio/out -czf out/HotAudio.driver.tar.gz HotAudio.driver

for bin in out/adspd out/hot-audiotest out/hot_audio_probe; do
    WEAK=$(nm -m "$bin" | grep "weak external" | grep -v "dynamically looked up" || true)
    if [ -n "$WEAK" ]; then
        echo "ERROR: unexpected weak external symbols in $bin:" >&2
        echo "$WEAK" >&2
        exit 1
    fi
done

ls -la out/adspd out/hot-audiotest out/hot_audio_probe out/HotAudio.driver.tar.gz

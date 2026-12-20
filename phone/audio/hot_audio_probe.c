/*
 * hot_audio_probe.c: tiny CoreAudio AudioQueue probe.
 * Usage: hot_audio_probe [delay_seconds] [duration_ms]
 * Writes through AudioQueue -> CoreAudio/HotAudio.driver -> /tmp/hot-audio.shm.
 */
#include <AudioToolbox/AudioToolbox.h>
#include <CoreFoundation/CoreFoundation.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <dlfcn.h>
#include <objc/runtime.h>
#include <objc/message.h>

#define RATE 48000
#define CHANNELS 2
#define FRAME_BYTES 4
#define CHUNK_FRAMES 2048u

struct probe_ctx {
    double freq_l;
    double freq_r;
    uint64_t total_frames;
    uint64_t cursor;
};

static void
probe_cb(void *user, AudioQueueRef aq, AudioQueueBufferRef buf)
{
    struct probe_ctx *c = user;
    int16_t *pcm = buf->mAudioData;
    uint32_t cap = buf->mAudioDataBytesCapacity / FRAME_BYTES;

    memset(pcm, 0, buf->mAudioDataBytesCapacity);
    if (c->cursor < c->total_frames) {
        uint64_t rem = c->total_frames - c->cursor;
        uint32_t n = rem < cap ? (uint32_t)rem : cap;
        for (uint32_t i = 0; i < n; i++) {
            uint64_t pos = c->cursor + i;
            double env = 1.0;
            if (pos < 960) env = 0.5 * (1.0 - cos(M_PI * (double)pos / 960.0));
            if (c->total_frames - pos < 2400)
                env = 0.5 * (1.0 - cos(M_PI * (double)(c->total_frames - pos) / 2400.0));
            double t = (double)pos / (double)RATE;
            pcm[i * 2] = (int16_t)lrint(sin(2.0 * M_PI * c->freq_l * t) * 11000.0 * env);
            pcm[i * 2 + 1] = (int16_t)lrint(sin(2.0 * M_PI * c->freq_r * t) * 11000.0 * env);
        }
        c->cursor += n;
    }
    buf->mAudioDataByteSize = cap * FRAME_BYTES;
    (void)AudioQueueEnqueueBuffer(aq, buf, 0, NULL);
}

static void
activate_playback_session(void)
{
    (void)dlopen("/System/Library/Frameworks/AVFAudio.framework/AVFAudio", RTLD_NOW | RTLD_GLOBAL);
    (void)dlopen("/System/Library/Frameworks/AVFoundation.framework/AVFoundation", RTLD_NOW | RTLD_GLOBAL);
    Class cls = (Class)objc_getClass("AVAudioSession");
    if (cls == NULL) {
        fprintf(stderr, "probe: avsession class missing\n");
        return;
    }
    id sess = ((id (*)(id, SEL))objc_msgSend)((id)cls, sel_registerName("sharedInstance"));
    if (sess == NULL) {
        fprintf(stderr, "probe: avsession sharedInstance nil\n");
        return;
    }
    id cat = (id)CFSTR("AVAudioSessionCategoryPlayback");
    void *err = NULL;
    BOOL ok_cat = ((BOOL (*)(id, SEL, id, unsigned long, void **))objc_msgSend)(
        sess, sel_registerName("setCategory:withOptions:error:"), cat, 1UL, &err);
    void *aerr = NULL;
    BOOL ok_act = ((BOOL (*)(id, SEL, BOOL, void **))objc_msgSend)(
        sess, sel_registerName("setActive:error:"), YES, &aerr);
    fprintf(stderr, "probe: avsession cat=%d err=%ld active=%d err=%ld\n",
        (int)ok_cat, err != NULL ? (long)(intptr_t)err : 0L,
        (int)ok_act, aerr != NULL ? (long)(intptr_t)aerr : 0L);
}

static void
dump_hal_log(const char *tag)
{
    int fd = open("/tmp/hotaudio.log", O_RDONLY);
    if (fd < 0) {
        fprintf(stderr, "probe: hal log %s: open failed errno=%d\n", tag, errno);
        return;
    }
    char buf[2048];
    ssize_t n;
    fprintf(stderr, "probe: ---- hal log %s ----\n", tag);
    while ((n = read(fd, buf, sizeof(buf) - 1)) > 0) {
        buf[n] = 0;
        fprintf(stderr, "%s", buf);
    }
    close(fd);
    fprintf(stderr, "probe: ---- end hal log %s ----\n", tag);
}

int
main(int argc, char **argv)
{
    unsigned delay = argc > 1 ? (unsigned)strtoul(argv[1], NULL, 10) : 25u;
    unsigned ms = argc > 2 ? (unsigned)strtoul(argv[2], NULL, 10) : 700u;
    if (ms < 100u) ms = 100u;
    if (ms > 5000u) ms = 5000u;

    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    fprintf(stderr, "probe: start delay=%us beep=%ums\n", delay, ms);
    if (delay > 0) sleep(delay);
    activate_playback_session();
    fprintf(stderr, "probe: waiting 2s for HAL load\n");
    usleep(2000000);
    fprintf(stderr, "probe: creating AudioQueue\n");

    AudioStreamBasicDescription fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.mSampleRate = RATE;
    fmt.mFormatID = kAudioFormatLinearPCM;
    fmt.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
    fmt.mBytesPerPacket = FRAME_BYTES;
    fmt.mFramesPerPacket = 1;
    fmt.mBytesPerFrame = FRAME_BYTES;
    fmt.mChannelsPerFrame = CHANNELS;
    fmt.mBitsPerChannel = 16;

    struct probe_ctx ctx = { 523.25, 659.25, ((uint64_t)ms * RATE) / 1000ull, 0 };
    AudioQueueRef aq = NULL;
    OSStatus st = AudioQueueNewOutput(&fmt, probe_cb, &ctx,
        CFRunLoopGetCurrent(), kCFRunLoopCommonModes, 0, &aq);
    fprintf(stderr, "probe: AudioQueueNewOutput st=%d aq=%p\n", (int)st, (void *)aq);
    if (st != noErr || aq == NULL) {
        fprintf(stderr, "probe: FAIL newoutput\n");
        return 1;
    }
    (void)AudioQueueSetParameter(aq, kAudioQueueParam_Volume, 1.0f);
    {
        CFStringRef uid = CFSTR("Speaker");
        OSStatus pst = AudioQueueSetProperty(aq, kAudioQueueProperty_CurrentDevice, &uid, sizeof(uid));
        fprintf(stderr, "probe: set CurrentDevice=Speaker st=%d\n", (int)pst);
    }
    usleep(1500000);
    AudioQueueBufferRef bufs[4];
    for (int i = 0; i < 4; i++) {
        st = AudioQueueAllocateBuffer(aq, CHUNK_FRAMES * FRAME_BYTES, &bufs[i]);
        if (st != noErr) {
            fprintf(stderr, "probe: FAIL alloc i=%d st=%d\n", i, (int)st);
            AudioQueueDispose(aq, true);
            return 1;
        }
        probe_cb(&ctx, aq, bufs[i]);
    }
    st = AudioQueueStart(aq, NULL);
    fprintf(stderr, "probe: AudioQueueStart st=%d\n", (int)st);
    if (st != noErr) {
        fprintf(stderr, "probe: FAIL start -> AudioServicesPlaySystemSound(1007)\n");
        usleep(800000);
        dump_hal_log("after-fail");
        AudioQueueDispose(aq, true);
        AudioServicesPlaySystemSound(1007);
        usleep(900000);
        return 2;
    }
    CFAbsoluteTime deadline = CFAbsoluteTimeGetCurrent() + (double)ms / 1000.0 + 0.8;
    while (CFAbsoluteTimeGetCurrent() < deadline) {
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.02, false);
    }
    dump_hal_log("after-run");
    AudioQueueStop(aq, true);
    AudioQueueDispose(aq, true);
    fprintf(stderr, "probe: done frames=%llu/%llu\n",
        (unsigned long long)ctx.cursor, (unsigned long long)ctx.total_frames);
    return 0;
}

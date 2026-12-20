/*
 * libbtvirt.dylib - injected into /usr/sbin/bluetoothd on raphael HackiOS.
 * Replaces bluetoothd's built-in virtual transport callbacks with a Unix-socket
 * bridge to the root btbridge helper (WCN3990 H4 UART).
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <mach/thread_act.h>
#include <mach/arm/thread_status.h>
#include <mach/vm_map.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <ptrauth.h>

#ifndef VM_PROT_COPY
#define VM_PROT_COPY 0x10
#endif

#define BT_BASE_OFF_REGS   0x2ef080ULL   /* BTVirtualTransportRegisterCBs */
#define BT_BASE_OFF_TABLE  0xb408e8ULL   /* built-in 5-callback table in __DATA */
#define BT_BASE_OFF_GOT_EXIT   0xac94b8ULL /* __exit auth_got slot */
#define BT_BASE_OFF_GOT__EXIT  0xac9808ULL /* _exit auth_got slot */
#define BT_BASE_OFF_MAC_ZERO0  0x11ffecULL /* str wzr,[x19] after sscanf(BT_DEVICE_ADDRESS) */
#define BT_BASE_OFF_MAC_ZERO1  0x11fff0ULL /* strh wzr,[x19,#4] after sscanf(BT_DEVICE_ADDRESS) */
#define BT_BASE_OFF_SERIAL_BR 0x1202b8ULL  /* cmn w0,#1 / b.ne after access(/dev/cu.bluetooth) */

static uintptr_t g_base = 0;

static int g_logfd = -1;

static uint64_t mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void dlog_init(void)
{
    static const char *paths[] = {
        "/private/var/local/btvirt.log",
        "/private/var/tmp/btvirt.log",
        "/private/var/mobile/btvirt.log",
        "/private/var/mobile/Library/Logs/btvirt.log",
    };
    for (unsigned i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        int fd = open(paths[i], O_WRONLY | O_APPEND);
        if (fd < 0) fd = open(paths[i], O_WRONLY | O_CREAT | O_APPEND, 0666);
        if (fd >= 0) { g_logfd = fd; return; }
    }
}

static void dlog(const char *fmt, ...)
{
    if (g_logfd < 0) return;
    char buf[1024];
    int n = snprintf(buf, sizeof(buf), "[btvirt %llu] ", (unsigned long long)(mono_ms() % 100000000ULL));
    va_list ap;
    va_start(ap, fmt);
    int m = vsnprintf(buf + n, sizeof(buf) - n, fmt, ap);
    va_end(ap);
    if (m < 0) return;
    n += m;
    if (n > (int)sizeof(buf) - 2) n = (int)sizeof(buf) - 2;
    buf[n++] = '\n';
    ssize_t w = write(g_logfd, buf, (size_t)n);
    (void)w;
}

static inline uint64_t sign_ia(uintptr_t addr)
{
#if defined(__arm64e__)
    uint64_t x = (uint64_t)addr;
    __asm__ volatile("paciza %0" : "+r"(x));
    return x;
#else
    return (uint64_t)addr;
#endif
}

typedef struct Channel {
    int idx;
    uint32_t cfg_type;
    uint32_t h4_type;
    void *status_block;
    void *read_block;
    void *write_block;
    unsigned long tx_pkts;
    unsigned long rx_pkts;
} Channel;

static Channel *g_ch[3];
static pthread_mutex_t g_chan_lock = PTHREAD_MUTEX_INITIALIZER;

static const char *g_sock_paths[] = {
    "/private/var/mobile/btvirt.sock",
    "/private/var/local/bt/hci.sock",
    "/private/var/tmp/btvirt.sock",
};
static int g_sock = -1;
static pthread_mutex_t g_sock_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_send_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_thread_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_reader_started = 0;
static unsigned long g_tx_pkts = 0, g_rx_pkts = 0, g_rx_drops = 0;
/* run168: last first-parameter byte (sub-opcode) sent per vendor opcode.  WCN3990
 * answers these with Unknown HCI Command and btvirt pads the CC; callbacks such
 * as 0xfe2c subop 0x0c/0x03 expect the return params to start with that subop. */
static volatile unsigned char g_vsc_subop[256];
static volatile unsigned char g_vsc_p1[256];
static volatile unsigned char g_vsc_subop_valid[256];

static void log_hexline(const char *tag, unsigned long idx, const unsigned char *p, int n)
{
    char line[420];
    int q = snprintf(line, sizeof(line), "%s[%lu] h4=%02x len=%d", tag, idx, p[0], n);
    int m = n < 48 ? n : 48;
    for (int i = 0; i < m && q < (int)sizeof(line) - 4; i++)
        q += snprintf(line + q, sizeof(line) - q, " %02x", p[i]);
    if (m < n) snprintf(line + q, sizeof(line) - q, " ...");
    dlog("%s", line);
}

static int try_connect_once(void)
{
    for (unsigned i = 0; i < sizeof(g_sock_paths) / sizeof(g_sock_paths[0]); i++) {
        int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0) return -1;
        struct sockaddr_un a;
        memset(&a, 0, sizeof(a));
        a.sun_family = AF_UNIX;
        strncpy(a.sun_path, g_sock_paths[i], sizeof(a.sun_path) - 1);
        if (connect(fd, (struct sockaddr *)&a, sizeof(a)) == 0) {
            dlog("connected to bridge %s fd=%d", g_sock_paths[i], fd);
            return fd;
        }
        close(fd);
    }
    return -1;
}

typedef void (*read_invoke_fn)(void *block, int status, void *data, uint32_t size);
static uint64_t call_blt_u64(uint64_t off);

/* run139: deliver RX callbacks on bluetoothd's own HCI timer/timer-wheel worker
 * thread (the same serialized thread that runs the HCI command scheduler via
 * 0x22740/0x217e0 callbacks).  Our socket reader thread only enqueues jobs;
 * a periodic pump scheduled on the 0x217e0 timer wheel drains them, which
 * prevents concurrent 0x1f8c0 executions / HCI queue corruption. */
typedef struct RxJob {
    int idx;
    uint32_t plen;
    unsigned char *heap;
    void *block;
    struct RxJob *next;
} RxJob;

static RxJob *g_rxq_head = NULL, *g_rxq_tail = NULL;
static pthread_mutex_t g_rxq_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile int g_pump_armed = 0;
static volatile int g_pump_ever = 0;
static volatile int g_rxq_count = 0;
static volatile int g_sched_log = 0;
static unsigned long g_pump_ticks = 0, g_pump_delivered = 0;
static uint64_t g_pump_last_work_ms = 0;

static int call_blt_sched4(uint64_t off, uint64_t a0, uint64_t a1, uint32_t a2, uint64_t a3)
{
    uint64_t raw = sign_ia(g_base + (uintptr_t)off);
    int (*fn)(uint64_t, uint64_t, uint32_t, uint64_t) = NULL;
    memcpy(&fn, &raw, sizeof(fn));
    return fn(a0, a1, a2, a3);
}

static void rx_pump(void *arg);

/* delay_units: 0 = immediate, 1 = 100 ms (bt timer wheel granularity) */
static int schedule_rx_pump(uint32_t delay_units)
{
    if (__atomic_exchange_n(&g_pump_armed, 1, __ATOMIC_ACQ_REL)) return 1;
    void *tq = *(void * volatile *)(g_base + 0xb585c8ULL);
    if (!tq) {
        __atomic_store_n(&g_pump_armed, 0, __ATOMIC_RELEASE);
        return 0;
    }
    uint64_t fn = sign_ia((uintptr_t)&rx_pump);
    int rc = call_blt_sched4(0x217e0ULL, fn, 0, delay_units, 0);
    int sl = __atomic_fetch_add(&g_sched_log, 1, __ATOMIC_RELAXED);
    if (rc != 0) {
        dlog("RXPUMP: schedule rc=0x%x delay=%u tq=%p", rc, delay_units, tq);
        __atomic_store_n(&g_pump_armed, 0, __ATOMIC_RELEASE);
    } else if (sl < 6) {
        dlog("RXPUMP: armed tq=%p delay_units=%u", tq, delay_units);
    }
    return rc == 0;
}

static void rx_pump(void *arg)
{
    (void)arg;
    __atomic_store_n(&g_pump_armed, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_pump_ever, 1, __ATOMIC_RELEASE);
    g_pump_ticks++;
    int n = 0;
    for (;;) {
        RxJob *j = NULL;
        pthread_mutex_lock(&g_rxq_lock);
        j = g_rxq_head;
        if (j) {
            g_rxq_head = j->next;
            if (!g_rxq_head) g_rxq_tail = NULL;
            __atomic_sub_fetch(&g_rxq_count, 1, __ATOMIC_ACQ_REL);
        }
        pthread_mutex_unlock(&g_rxq_lock);
        if (!j) break;
        if (j->block) {
            uintptr_t raw = 0;
            memcpy(&raw, (const void *)((const char *)j->block + 0x10), sizeof(raw));
            read_invoke_fn fn = NULL;
            memcpy(&fn, &raw, sizeof(fn));
            if (g_pump_delivered < 80) {
                char tname[32] = {0};
                pthread_getname_np(pthread_self(), tname, sizeof(tname));
                dlog("DELIVER ch%d len=%u block=%p heap=%p raw=%p thr=%s",
                     j->idx, j->plen, j->block, j->heap, (void *)raw, tname);
            }
            fn(j->block, 0, j->heap, j->plen);
            g_pump_delivered++;
        } else {
            free(j->heap);
            g_rx_drops++;
        }
        free(j);
        if (++n >= 32) break;
    }
    if (n > 0) g_pump_last_work_ms = mono_ms();
    uint64_t now = mono_ms();
    uint32_t next_delay = (n > 0 || __atomic_load_n(&g_rxq_count, __ATOMIC_ACQUIRE) > 0 ||
                           (g_pump_last_work_ms && now - g_pump_last_work_ms < 12)) ? 0 : 1;
    if (!schedule_rx_pump(next_delay)) {
        dlog("RXPUMP: rearm failed; will retry via observer");
    }
    if (g_pump_ticks <= 3 || g_pump_ticks % 300 == 0)
        dlog("RXPUMP: ticks=%lu delivered=%lu qcount=%d", g_pump_ticks, g_pump_delivered,
             __atomic_load_n(&g_rxq_count, __ATOMIC_ACQUIRE));
}

static void deliver_rx(int idx, unsigned char *payload, uint32_t plen)
{
    pthread_mutex_lock(&g_chan_lock);
    Channel *ch = (idx >= 0 && idx < 3) ? g_ch[idx] : NULL;
    void *block = ch ? ch->read_block : NULL;
    if (ch) ch->rx_pkts++;
    pthread_mutex_unlock(&g_chan_lock);
    if (!block) {
        if (g_rx_drops < 16) dlog("rx ch%d dropped (no read block) len=%u", idx, plen);
        g_rx_drops++;
        return;
    }
    /* bluetoothd's read callback takes ownership of the data buffer and frees it. */
    unsigned char *heap = malloc(plen ? plen : 1);
    if (!heap) {
        if (g_rx_drops < 16) dlog("rx ch%d drop malloc failed len=%u", idx, plen);
        g_rx_drops++;
        return;
    }
    if (plen) memcpy(heap, payload, plen);
    RxJob *j = (RxJob *)calloc(1, sizeof(*j));
    if (!j) { free(heap); g_rx_drops++; return; }
    j->idx = idx; j->plen = plen; j->heap = heap; j->block = block;
    pthread_mutex_lock(&g_rxq_lock);
    if (g_rxq_tail) g_rxq_tail->next = j; else g_rxq_head = j;
    g_rxq_tail = j;
    __atomic_add_fetch(&g_rxq_count, 1, __ATOMIC_ACQ_REL);
    pthread_mutex_unlock(&g_rxq_lock);
    if (g_rx_pkts <= 80) dlog("QUEUE ch%d len=%u heap=%p block=%p", idx, plen, heap, block);
    if (!__atomic_load_n(&g_pump_ever, __ATOMIC_ACQUIRE))
        schedule_rx_pump(0);
}

static void parse_rx_stream(unsigned char *b, int *plen)
{
    while (*plen > 0) {
        unsigned char t = b[0];
        int need = -1, idx = -1;
        if (t == 0x04) { if (*plen < 3) return; need = 3 + b[2]; idx = 0; }
        else if (t == 0x02) { if (*plen < 5) return; need = 5 + b[3] + (b[4] << 8); idx = 1; }
        else if (t == 0x03) { if (*plen < 4) return; need = 4 + b[3]; idx = 2; }
        else if (t == 0x05) { if (*plen < 5) return; need = 5 + b[3] + (b[4] << 8); idx = 1; }
        else { memmove(b, b + 1, (size_t)(*plen - 1)); (*plen)--; continue; }
        if (need <= 0 || need > 8192) { memmove(b, b + 1, (size_t)(*plen - 1)); (*plen)--; continue; }
        if (*plen < need) return;
        unsigned long pk = ++g_rx_pkts;
        /* run150: WCN3990 doesn't implement Broadcom OLYMPIC VSC 0xfce2.
         * bluetoothd's VM/Broadcom init treats Unknown HCI Command on
         * SET_EXT_SCAN_LIMITS as fatal (0xe12). A status-only CC is enough
         * for these SET VSCs, so rewrite status=1 -> 0. */
        if (b[0] == 0x04 && need >= 7 && b[1] == 0x0e && b[2] >= 4) {
            unsigned op = (unsigned)b[4] | ((unsigned)b[5] << 8);
            if (op == 0xfce9 || op == 0xfd23) {
                /* run155: fce9/fd23 are the sub-opcode vendor family; _BCM_SubOpcodeChecker
                 * consumes one byte from the CC params and compares it to the expected
                 * subopcode (0x22948 entries). Padding zeros turns that byte into 0x00 and
                 * the expected-event entry never matches (run154 stall at TX52 -> fatal
                 * 0xe12 BD_VSC_LE_META_ENA_FEATURES). Keep WCN3990's status-only failure CC:
                 * the bytes-exhausted path makes the checker accept it and the callback just
                 * logs status 0x2bd (run153). */
                dlog("VSC_CC_KEEP_SUBOP opcode=0x%04x status=0x%02x", op, (unsigned)b[6]);
            } else if (op >= 0xfc00 && b[2] == 4) {
                /* run153/154: _BCM_ByteStreamEventParser (0x8ca54) refuses to invoke the VSC
                 * completion callback unless the CC stream has >1 bytes of return params
                 * left after status; WCN3990's Unknown-Command CC has none, so pad with 4
                 * zero bytes and force status 0. run154: apply to every vendor-specific
                 * opcode (0xfc00+) since Apple's init also sends 0xfe37 etc. which WCN3990
                 * rejects as Unknown HCI Command and bluetoothd turns into fatal 0x2bd.
                 * run155: excludes fce9/fd23 sub-opcode family (above).
                 * run167: 0xfe2c subop=0x02 callback asserts if fewer than 5 bytes
                 * remain (ByteStream_NumReadBytesAvail >= 2); raise default pad to 8. */
                unsigned pad = (op == 0xfe3b) ? 40 : 8;
                if (*plen + (int)pad <= 16384) {
                    unsigned char oldst = b[6];
                    unsigned char oldplen = b[2];
                    memmove(b + need + (int)pad, b + need, (size_t)(*plen - need));
                    *plen += (int)pad;
                    b[2] = (unsigned char)(oldplen + pad);
                    b[6] = 0;
                    for (unsigned i = 0; i < pad; i++) b[7 + i] = 0;
                    /* run173: Apple's expected-event templates for 0xfe29/0xfe37/0xfe3b/fce2
                     * compare the first two return params after status against the command's
                     * first two params (ENQ s0/s1). Zero padding made those entries never match:
                     * bluetoothd retried the whole VSC loop until TIMEOUT621 op=0xfe29.
                     * Echo the first two command parameters in the padded CC. */
                    unsigned p0 = 0, p1 = 0;
                    if (__atomic_load_n(&g_vsc_subop_valid[op & 0xff], __ATOMIC_ACQUIRE)) {
                        p0 = g_vsc_subop[op & 0xff];
                        p1 = g_vsc_p1[op & 0xff];
                        b[7] = (unsigned char)p0;
                        b[8] = (unsigned char)p1;
                    }
                    need += (int)pad;
                    if (op == 0xfe3b) dlog("VSC_CC_FE3B_STATS old_status=0x%02x pk=%lu plen=%u pad=%u p0=0x%02x p1=0x%02x", oldst, pk, (unsigned)b[2], pad, p0, p1);
                    else if (op == 0xfe2c) dlog("VSC_CC_PAD_OK opcode=0x%04x old_status=0x%02x pk=%lu plen=%u sub=0x%02x p1=0x%02x", op, oldst, pk, (unsigned)b[2], p0, p1);
                    else dlog("VSC_CC_PAD_OK opcode=0x%04x old_status=0x%02x pk=%lu plen=%u p0=0x%02x p1=0x%02x", op, oldst, pk, (unsigned)b[2], p0, p1);
                }
            }
        }
        /*
         * run164/165: WCN3990 firmware emits verbose debug/log frames on UART that
         * the bridge can frame as H4 packets (verbose ISO, ACL/SCO with an
         * out-of-range handle, or event code 0x00). bluetoothd crashes on them:
         *   - short vendor event 04 ff plen<5 -> bcm_vsc.c:450 assertion (run163)
         *   - event code 0x00 (run164 RX 04 00 70) or 0x94 (run165 RX 04 94 3c)
         *     -> "Bluetooth fatal error - crashing { reason=607 }" on StackLoop.
         *     Valid HCI events are 0x01-0x5f plus vendor 0xff; anything else here
         *     is mis-framed firmware debug bytes.
         * Drop debug/noise frames before handing them to bluetoothd. Real HCI
         * handles are 0x0000-0x0eff; event code 0x00 is not a valid HCI event.
         */
        int rxnoise = 0;
        if (t == 0x05) rxnoise = 1;
        else if (t == 0x02 || t == 0x03) {
            unsigned h = (unsigned)b[1] | (((unsigned)b[2] & 0x0fU) << 8);
            if (h > 0x0effU || (t == 0x03 && need <= 4)) rxnoise = 1;
        } else if (t == 0x04 && (b[1] == 0x00 || (b[1] != 0xff && b[1] > 0x5f) || (b[1] == 0xff && b[2] < 5))) rxnoise = 1;
        if (rxnoise) {
            g_rx_drops++;
            if (g_rx_drops < 32) log_hexline((b[0] == 0x04 && b[1] == 0xff) ? "VSC_EVT_DROP" : "NOISE_DROP", pk, b, need);
            memmove(b, b + need, (size_t)(*plen - need));
            *plen -= need;
            continue;
        }
        if (pk <= 60) log_hexline("RX", pk, b, need);
        deliver_rx(idx, b + 1, (uint32_t)(need - 1));
        memmove(b, b + need, (size_t)(*plen - need));
        *plen -= need;
    }
}

static void *reader_main(void *arg)
{
    (void)arg;
    unsigned char buf[16384];
    int len = 0;
    unsigned last_fail_log = 0;
    for (;;) {
        int fd = g_sock;
        if (fd < 0) {
            int nfd = try_connect_once();
            if (nfd < 0) {
                usleep(80000);
                continue;
            }
            pthread_mutex_lock(&g_sock_lock);
            if (g_sock < 0) g_sock = nfd;
            else { close(nfd); nfd = -1; }
            pthread_mutex_unlock(&g_sock_lock);
            if (nfd >= 0) { len = 0; last_fail_log = 0; }
            continue;
        }
        ssize_t r = read(fd, buf + len, sizeof(buf) - (size_t)len);
        if (r > 0) {
            len += (int)r;
            parse_rx_stream(buf, &len);
            if (len == (int)sizeof(buf)) {
                dlog("rx buffer overflow, dropping %d bytes", len);
                len = 0;
            }
        } else if (r == 0) {
            dlog("bridge EOF, reconnecting");
            pthread_mutex_lock(&g_sock_lock);
            if (g_sock == fd) { close(fd); g_sock = -1; }
            pthread_mutex_unlock(&g_sock_lock);
            len = 0;
            usleep(80000);
        } else {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) { usleep(1000); continue; }
            unsigned now = (unsigned)(mono_ms() / 1000);
            if (now != last_fail_log) { dlog("bridge read error: %s, reconnecting", strerror(errno)); last_fail_log = now; }
            pthread_mutex_lock(&g_sock_lock);
            if (g_sock == fd) { close(fd); g_sock = -1; }
            pthread_mutex_unlock(&g_sock_lock);
            len = 0;
            usleep(80000);
        }
    }
    return NULL;
}

static void ensure_reader_thread(void)
{
    pthread_mutex_lock(&g_thread_lock);
    if (!g_reader_started) {
        pthread_t th;
        if (pthread_create(&th, NULL, reader_main, NULL) == 0) {
            pthread_detach(th);
            g_reader_started = 1;
            dlog("reader thread started");
        }
    }
    pthread_mutex_unlock(&g_thread_lock);
}

static int wait_socket(int timeout_ms)
{
    uint64_t t0 = mono_ms();
    int logged = 0;
    for (;;) {
        int fd = g_sock;
        if (fd >= 0) return fd;
        if (!logged) { dlog("waiting for bridge socket (timeout %d ms)", timeout_ms); logged = 1; }
        if ((int)(mono_ms() - t0) >= timeout_ms) return -1;
        usleep(10000);
    }
}

static int sock_send_all(int fd, const unsigned char *p, int n)
{
    int off = 0;
    while (off < n) {
        ssize_t w = send(fd, p + off, (size_t)(n - off), MSG_NOSIGNAL);
        if (w > 0) { off += (int)w; continue; }
        if (w < 0 && errno == EINTR) continue;
        return -1;
    }
    return 0;
}

/* ---------------- virtual transport callbacks ---------------- */
static void cb_init(void *cfg)
{
    dlog("cb0 init cfg=%p", cfg);
}

static int cb_create(void *cfg, uint64_t *out_handle)
{
    uint32_t typ = cfg ? *(uint32_t *)cfg : 0;
    int idx = -1;
    if (typ == 2) idx = 0;
    else if (typ == 3) idx = 1;
    else if (typ == 5) idx = 2;
    if (idx < 0) {
        for (int i = 0; i < 3; i++) if (!g_ch[i]) { idx = i; break; }
        if (idx < 0) idx = 0;
    }
    Channel *ch = calloc(1, sizeof(*ch));
    if (!ch) return 0;
    ch->idx = idx;
    ch->cfg_type = typ;
    ch->h4_type = idx == 0 ? 0x01 : idx == 1 ? 0x02 : 0x03;
    if (cfg) {
        ch->status_block = *(void **)((char *)cfg + 0x10);
        ch->read_block = *(void **)((char *)cfg + 0x30);
        ch->write_block = *(void **)((char *)cfg + 0x38);
    }
    pthread_mutex_lock(&g_chan_lock);
    g_ch[idx] = ch;
    pthread_mutex_unlock(&g_chan_lock);
    *out_handle = (uint64_t)(uintptr_t)ch;
    ensure_reader_thread();
    int armed = schedule_rx_pump(0);
    dlog("cb1 create cfg_type=%u idx=%d handle=%p read=%p status=%p write=%p tq=%p pumpArmed=%d",
         typ, idx, (void *)ch, ch->read_block, ch->status_block, ch->write_block,
         *(void * volatile *)(g_base + 0xb585c8ULL), armed);
    return 1;
}

static int cb_release(uint64_t *handlep)
{
    dlog("cb2 release handlep=%p", (void *)handlep);
    if (!handlep) return 1;
    uint64_t h = *handlep;
    if (h) {
        Channel *ch = (Channel *)(uintptr_t)h;
        pthread_mutex_lock(&g_chan_lock);
        ch->read_block = NULL;
        if (ch->idx >= 0 && ch->idx < 3 && g_ch[ch->idx] == ch) g_ch[ch->idx] = NULL;
        pthread_mutex_unlock(&g_chan_lock);
        *handlep = 0;
    }
    return 1;
}

static int cb_send(uint64_t handle, unsigned char *buf, uint32_t len, int *status_out,
                   int timeout, void (*free_buf)(void *))
{
    Channel *ch = (Channel *)(uintptr_t)handle;
    int ret = 0x4b5;
    unsigned char pkt[4096];
    (void)timeout;
    if (!ch || len + 1 > sizeof(pkt)) {
        dlog("cb3 send bad handle/len handle=%p len=%u", (void *)ch, len);
        if (free_buf && buf) free_buf(buf);
        return 0x4b5;
    }
    unsigned long seq = ++ch->tx_pkts;
    if (ch->idx == 0 && len >= 4) {
        unsigned op = (unsigned)buf[0] | ((unsigned)buf[1] << 8);
        if (op >= 0xfc00 && buf[2] >= 1) {
            g_vsc_subop[op & 0xff] = buf[3];
            g_vsc_p1[op & 0xff] = (buf[2] >= 2) ? buf[4] : 0;
            __atomic_store_n(&g_vsc_subop_valid[op & 0xff], 1, __ATOMIC_RELEASE);
            if (op == 0xfe2c)
                dlog("TX_FE2C subop=0x%02x p1=0x%02x len=%u", (unsigned)buf[3], (unsigned)((buf[2] >= 2) ? buf[4] : 0), len);
        }
    }
    if (seq <= 80 || seq % 200 == 0) {
        char line[420];
        int q = snprintf(line, sizeof(line), "TX[%lu] ch%d h4=%02x len=%u", seq, ch->idx, ch->h4_type, len);
        unsigned m = len < 48 ? len : 48;
        for (unsigned i = 0; i < m && q < (int)sizeof(line) - 4; i++)
            q += snprintf(line + q, sizeof(line) - q, " %02x", buf[i]);
        dlog("%s", line);
    }
    pkt[0] = (unsigned char)ch->h4_type;
    if (len) memcpy(pkt + 1, buf, len);
    int fd = wait_socket(30000);
    if (fd < 0) {
        dlog("cb3 send: bridge socket not ready");
    } else {
        pthread_mutex_lock(&g_send_lock);
        int rc = sock_send_all(fd, pkt, (int)len + 1);
        pthread_mutex_unlock(&g_send_lock);
        if (rc == 0) {
            ret = 0x271;
            g_tx_pkts++;
        } else {
            dlog("cb3 send failed: %s", strerror(errno));
        }
    }
    if (status_out) *status_out = (ret == 0x271) ? 0 : 1;
    if (free_buf && buf) free_buf(buf);
    return ret;
}

static int cb_check(uint64_t handle)
{
    return handle ? 1 : 0;
}

/* ---------------- exit diagnostics ---------------- */
__attribute__((noreturn))
static void hook_exit(int code)
{
    uintptr_t lr = (uintptr_t)__builtin_return_address(0);
#if __has_feature(ptrauth_calls)
    lr = (uintptr_t)ptrauth_strip((void *)lr, ptrauth_key_return_address);
#endif
    dlog("HOOK exit code=%d lr=%p bluetoothd_off=0x%llx", code, (void *)lr,
         (unsigned long long)(lr - g_base));
    syscall(SYS_exit, code);
    __builtin_unreachable();
}

static void patch_auth_got(uintptr_t base, uint64_t off, const char *name)
{
    uintptr_t slot = base + (uintptr_t)off;
    size_t ps = (size_t)sysconf(_SC_PAGESIZE);
    uintptr_t page = slot & ~(uintptr_t)(ps - 1);
    kern_return_t kr = vm_protect(mach_task_self(), (vm_address_t)page, (vm_size_t)ps, FALSE,
                                  VM_PROT_READ | VM_PROT_WRITE);
    if (kr != KERN_SUCCESS) {
        if (mprotect((void *)page, ps, PROT_READ | PROT_WRITE) != 0) {
            dlog("hook %s vm_protect=%d mprotect failed: %s", name, (int)kr, strerror(errno));
            return;
        }
    }
    void *fn = ptrauth_sign_unauthenticated((void *)&hook_exit, ptrauth_key_asia, (void *)slot);
    *(volatile uintptr_t *)slot = (uintptr_t)fn;
    __asm__ volatile("dmb ish" ::: "memory");
    vm_protect(mach_task_self(), (vm_address_t)page, (vm_size_t)ps, FALSE, VM_PROT_READ);
    dlog("hook %s installed slot=%p fn=%p", name, (void *)slot, fn);
}


static int patch_text_u32(uintptr_t base, uint64_t off, uint32_t val, const char *name);

/* run143: intercept FatalBTError handler at 0x1bd660 (reason in x0, context in x1,
   caller return address in x30) to identify which fatal check kills bluetoothd. */
__attribute__((noreturn, noinline))
static void fatal_hook(uint64_t reason, const char *ctx)
{
    uintptr_t lr = (uintptr_t)__builtin_return_address(0);
#if __has_feature(ptrauth_calls)
    lr = (uintptr_t)ptrauth_strip((void *)lr, ptrauth_key_return_address);
#endif
    dlog("FATAL_HOOK reason=%llu caller_off=0x%llx ctx=%s",
         (unsigned long long)reason, (unsigned long long)(lr - g_base),
         ctx ? ctx : "(null)");
    syscall(SYS_exit, 1);
    __builtin_unreachable();
}

static void install_fatal_hook(uintptr_t base)
{
    uint64_t fn = (uint64_t)(uintptr_t)&fatal_hook;
    patch_text_u32(base, 0x1bd660ULL, 0x58000050U, "fatal_ldr_x16"); /* ldr x16, #8 */
    patch_text_u32(base, 0x1bd664ULL, 0xd61f0200U, "fatal_br_x16");  /* br x16 */
    patch_text_u32(base, 0x1bd668ULL, (uint32_t)(fn & 0xffffffffULL), "fatal_fn_lo");
    patch_text_u32(base, 0x1bd66cULL, (uint32_t)(fn >> 32), "fatal_fn_hi");
}

/* run144: HCI init step completion helper at 0x24da20(status, label).
   Called after every HCI init sub-step (including successes); logs status/label
   so we can see exactly which step returns the error that lands in 0x24ef00. */
__attribute__((used)) uint64_t step_log(uint64_t status, const char *label, uintptr_t lr)
{
#if __has_feature(ptrauth_calls)
    lr = (uintptr_t)ptrauth_strip((void *)lr, ptrauth_key_return_address);
#endif
    /* run147: WCN3990 advertises no Write Default Erroneous Data Reporting bit
       (supported-cmds byte 18 bit 3 = 0). Apple's HCI init sends it as a required
       final step; force the bit in the runtime supported-commands table so the
       local gate in 0x187d8 lets the command through. Re-set at every step since
       HCIAPI_Init_Vars and ReadLocalSupportedCommands overwrite the table. */
    volatile uint8_t *sup = (volatile uint8_t *)(g_base + 0xbb9698ULL);
    uint8_t b18 = sup[0x12];
    if (!(b18 & 0x08)) {
        sup[0x12] = (uint8_t)(b18 | 0x08);
        dlog("SUPCMD force byte18 0x%02x -> 0x%02x", b18, sup[0x12]);
    }
    dlog("STEP status=%llu label=%s lr_off=0x%llx",
         (unsigned long long)status, label ? label : "(null)",
         (unsigned long long)(lr - g_base));
    /* If the controller rejects this optional Apple-required command, keep init
       alive by treating this single step as success. */
    if (status && label && (strstr(label, "ErroneousDataReporting") || strstr(label, "WriteDefaultErroneousDataReporting"))) {
        dlog("STEP_FORCE_OK label=%s was_status=0x%llx", label,
             (unsigned long long)status);
        return 0;
    }
    return status;
}

__attribute__((used)) uintptr_t step_resume_addr;
extern void step_hook(void);
__asm__(
    ".text\n"
    ".align 2\n"
    ".globl _step_hook\n"
    "_step_hook:\n"
    "  sub sp, sp, #0x60\n"
    "  stp x29, x30, [sp, #0x40]\n"
    "  stp x0, x1, [sp, #0x10]\n"
    "  stp x2, x3, [sp, #0x20]\n"
    "  stp x8, x9, [sp, #0x30]\n"
    "  mov x29, sp\n"
    "  mov x2, x30\n"
    "  ldr x0, [sp, #0x10]\n"
    "  ldr x1, [sp, #0x18]\n"
    "  bl _step_log\n"
    "  str x0, [sp, #0x10]\n"
    "  ldp x8, x9, [sp, #0x30]\n"
    "  ldp x2, x3, [sp, #0x20]\n"
    "  ldp x0, x1, [sp, #0x10]\n"
    "  ldp x29, x30, [sp, #0x40]\n"
    "  add sp, sp, #0x60\n"
    "  pacibsp\n"
    "  sub sp, sp, #0x40\n"
    "  stp x22, x21, [sp, #0x10]\n"
    "  stp x20, x19, [sp, #0x20]\n"
    "  adrp x16, _step_resume_addr@PAGE\n"
    "  ldr x16, [x16, _step_resume_addr@PAGEOFF]\n"
    "  br x16\n"
);

/* run146: HCIAPI_Init completion callback at 0x24ef00(status). Logs the
   real status value/caller before applying the state=2/3 transition. */
static void finish_hook(uint32_t status)
{
    uintptr_t lr = (uintptr_t)__builtin_return_address(0);
#if __has_feature(ptrauth_calls)
    lr = (uintptr_t)ptrauth_strip((void *)lr, ptrauth_key_return_address);
#endif
    dlog("FINISH_HOOK status=0x%x (%u) caller_off=0x%llx",
         status, status, (unsigned long long)(lr - g_base));
    *(volatile uint32_t *)(g_base + 0xbb9678ULL) = status ? 3U : 2U;
    *(volatile uintptr_t *)(g_base + 0xb4acd8ULL) = 0;
}

static void install_finish_hook(uintptr_t base)
{
    uint64_t fn = (uint64_t)(uintptr_t)&finish_hook;
    patch_text_u32(base, 0x24ef00ULL, 0x58000050U, "fin_ldr_x16");
    patch_text_u32(base, 0x24ef04ULL, 0xd61f0200U, "fin_br_x16");
    patch_text_u32(base, 0x24ef08ULL, (uint32_t)(fn & 0xffffffffULL), "fin_fn_lo");
    patch_text_u32(base, 0x24ef0cULL, (uint32_t)(fn >> 32), "fin_fn_hi");
}

static void install_step_hook(uintptr_t base)
{
    uint64_t fn = (uint64_t)(uintptr_t)&step_hook;
    step_resume_addr = base + 0x24da30ULL;
    dlog("step hook resume=%p", (void *)step_resume_addr);
    patch_text_u32(base, 0x24da20ULL, 0x58000050U, "step_ldr_x16");
    patch_text_u32(base, 0x24da24ULL, 0xd61f0200U, "step_br_x16");
    patch_text_u32(base, 0x24da28ULL, (uint32_t)(fn & 0xffffffffULL), "step_fn_lo");
    patch_text_u32(base, 0x24da2cULL, (uint32_t)(fn >> 32), "step_fn_hi");
}

/* ================= run151: expected-event / VSC-completion tracing =================
 * Goal: find out why the second 0xfce2 VSC (TX45, BD_VSC_OLYMPIC_SET_EXT_SCAN_LIMITS)
 * never wakes 0x100021a60's condvar even though a status=0 Command Complete is delivered.
 * Hooks (all pure tracing, no behaviour change):
 *   0x1000221f8  leaf wrapper that forwards (stream, opcode, out) to 0x1000220e8
 *                expected-event matcher; logs args, queue snapshot, and match result.
 *   0x10001ec8c  expected-event enqueue; logs the template being queued.
 *   0x1000225c8  VSC completion callback (the only signaler of cond 0x100bb9d30).
 */
static void dump_expq151(const char *tag)
{
    uintptr_t base = g_base;
    unsigned cnt = *(volatile uint16_t *)(base + 0xb4b0d8ULL);
    uintptr_t ent = (uintptr_t)*(volatile uint64_t *)(base + 0xb4b0e8ULL);
    uintptr_t checker = *(volatile uintptr_t *)(base + 0xb4b0f0ULL);
    uintptr_t sendp = *(volatile uintptr_t *)(base + 0xb4ba48ULL);
    uintptr_t checker_s = checker, send_s = sendp;
#if __has_feature(ptrauth_calls)
    if (checker) checker_s = (uintptr_t)ptrauth_strip((void *)checker, ptrauth_key_asia);
    if (sendp) send_s = (uintptr_t)ptrauth_strip((void *)sendp, ptrauth_key_asia);
#endif
    dlog("EXPQ[%s] cnt=%u ent=%p checker=%p(off=0x%llx) sendfn=%p(off=0x%llx)", tag, cnt,
         (void *)ent, (void *)checker, (unsigned long long)(checker_s - base),
         (void *)sendp, (unsigned long long)(send_s - base));
    if (ent < base || ent > base + 0x60000000ULL) return;
    unsigned n = cnt > 12 ? 12 : cnt;
    for (unsigned i = 0; i < n; i++) {
        volatile unsigned char *e = (volatile unsigned char *)(ent + (uintptr_t)i * 0x20);
        uint32_t w0 = *(volatile uint32_t *)(e + 0);
        uint32_t w4 = *(volatile uint32_t *)(e + 4);
        uint64_t cb = *(volatile uint64_t *)(e + 0x10);
        uint64_t cx = *(volatile uint64_t *)(e + 0x18);
        uintptr_t cb_s = (uintptr_t)cb;
#if __has_feature(ptrauth_calls)
        cb_s = (uintptr_t)ptrauth_strip((void *)cb, ptrauth_key_asia);
#endif
        dlog("EXPQ[%s][%u] w0=0x%08x op=0x%04x x6=0x%04x e0=0x%02x e1=0x%02x s0=0x%02x s1=0x%02x cb=%p cb_off=0x%llx ctx=%p",
             tag, i, w0, w4 & 0x0ffff, (w4 >> 16) & 0xffff,
             (unsigned)e[8], (unsigned)e[9], (unsigned)e[10], (unsigned)e[11],
             (void *)cb, (unsigned long long)(cb_s - g_base), (void *)cx);
    }
}

__attribute__((used)) uint64_t ee_pre_log(uint64_t stream, uint64_t opcode, uint64_t out)
{
    dlog("EE_PRE op=0x%04x stream=%p out=%p", (unsigned)(opcode & 0xffffU), (void *)stream, (void *)out);
    dump_expq151("pre");
    return 0;
}

__attribute__((used)) void ee_post_log(uint64_t ret, uint64_t opcode)
{
    unsigned cnt = *(volatile uint16_t *)(g_base + 0xb4b0d8ULL);
    dlog("EE_POST op=0x%04x ret=%u cnt=%u", (unsigned)(opcode & 0xffffU), (unsigned)(ret & 0xffffffffU), cnt);
}

__attribute__((used)) void enq_log(uint64_t tmpl, uint64_t outidx)
{
    if (tmpl < g_base || tmpl > g_base + 0x60000000ULL) {
        dlog("ENQ tmpl=%p outidx=%p (out of range)", (void *)tmpl, (void *)outidx);
        return;
    }
    volatile unsigned char *e = (volatile unsigned char *)tmpl;
    uint32_t w0 = *(volatile uint32_t *)(e + 0);
    uint32_t w4 = *(volatile uint32_t *)(e + 4);
    uint64_t cb = *(volatile uint64_t *)(e + 0x10);
    uint64_t cx = *(volatile uint64_t *)(e + 0x18);
    dlog("ENQ tmpl=%p outidx=%p w0=0x%08x op=0x%04x x6=0x%04x e0=0x%02x e1=0x%02x s0=0x%02x s1=0x%02x cb=%p ctx=%p",
         (void *)tmpl, (void *)outidx, w0, w4 & 0xffff, (w4 >> 16) & 0xffff,
         (unsigned)e[8], (unsigned)e[9], (unsigned)e[10], (unsigned)e[11],
         (void *)cb, (void *)cx);
}

__attribute__((used)) void vscdone_log(uint64_t status, uint64_t vscid)
{
    unsigned gstat = *(volatile uint32_t *)(g_base + 0xbb9d60ULL);
    unsigned cnt = *(volatile uint16_t *)(g_base + 0xb4b0d8ULL);
    dlog("VSCDONE status=0x%llx id=0x%llx gstat=%u cnt=%u", (unsigned long long)status,
         (unsigned long long)vscid, gstat, cnt);
}

extern void ee_hook(void);
__attribute__((used)) uintptr_t ee_target_addr;
__asm__(
    ".text\n"
    ".align 2\n"
    ".globl _ee_hook\n"
    "_ee_hook:\n"
    "  sub sp, sp, #0x60\n"
    "  stp x29, x30, [sp, #0x50]\n"
    "  stp x0, x1, [sp, #0x10]\n"
    "  stp x2, x3, [sp, #0x20]\n"
    "  mov x29, sp\n"
    "  bl _ee_pre_log\n"
    "  ldp x0, x1, [sp, #0x10]\n"
    "  ldp x2, x3, [sp, #0x20]\n"
    "  mov x3, x2\n"
    "  mov x2, x1\n"
    "  mov x1, x0\n"
    "  mov w0, #0xe\n"
    "  adrp x16, _ee_target_addr@PAGE\n"
    "  ldr x16, [x16, _ee_target_addr@PAGEOFF]\n"
    "  blr x16\n"
    "  str w0, [sp, #0x40]\n"
    "  ldr x1, [sp, #0x18]\n"
    "  ldr x0, [sp, #0x40]\n"
    "  bl _ee_post_log\n"
    "  ldr w0, [sp, #0x40]\n"
    "  ldp x29, x30, [sp, #0x50]\n"
    "  add sp, sp, #0x60\n"
    "  ret\n"
);

extern void enq_hook(void);
__attribute__((used)) uintptr_t enq_resume_addr;
__asm__(
    ".text\n"
    ".align 2\n"
    ".globl _enq_hook\n"
    "_enq_hook:\n"
    "  pacibsp\n"
    "  sub sp, sp, #0x40\n"
    "  stp x22, x21, [sp, #0x10]\n"
    "  stp x20, x19, [sp, #0x20]\n"
    "  stp x29, x30, [sp, #0x30]\n"
    "  add x29, sp, #0x30\n"
    "  mov x19, x1\n"
    "  mov x20, x0\n"
    "  bl _enq_log\n"
    "  adrp x16, _enq_resume_addr@PAGE\n"
    "  ldr x16, [x16, _enq_resume_addr@PAGEOFF]\n"
    "  br x16\n"
);

extern void vscdone_hook(void);
__attribute__((used)) uintptr_t vscdone_resume_addr;
__asm__(
    ".text\n"
    ".align 2\n"
    ".globl _vscdone_hook\n"
    "_vscdone_hook:\n"
    "  pacibsp\n"
    "  sub sp, sp, #0x60\n"
    "  stp x22, x21, [sp, #0x30]\n"
    "  stp x20, x19, [sp, #0x40]\n"
    "  stp x29, x30, [sp, #0x50]\n"
    "  stp x0, x1, [sp, #0x00]\n"
    "  add x29, sp, #0x50\n"
    "  bl _vscdone_log\n"
    "  ldp x0, x1, [sp, #0x00]\n"
    "  adrp x16, _vscdone_resume_addr@PAGE\n"
    "  ldr x16, [x16, _vscdone_resume_addr@PAGEOFF]\n"
    "  br x16\n"
);


/* ================= run170: expected-event timeout diagnostics =================
 * bluetoothd's expected-event timer handler at 0x2585c8 fires with reason code
 * 621 ("HCI expected event ... timedout") and jumps into FatalBTError through
 * the global callback at 0xb4b0c0.  Log which queue entry timed out so we can
 * see which opcode/subop bluetoothd is still waiting on after the padded CC.
 */
__attribute__((used)) void timeout_log(uint64_t obj, uint64_t a1)
{
    uintptr_t ent = 0;
    if (obj >= g_base && obj < g_base + 0x60000000ULL)
        ent = (uintptr_t)*(volatile uint64_t *)(obj + 8);
    dlog("TIMEOUT621_ENTER obj=%p x1=%p ent=%p", (void *)obj, (void *)a1, (void *)ent);
    if (ent < g_base || ent > g_base + 0x60000000ULL) return;
    volatile unsigned char *e = (volatile unsigned char *)ent;
    uint32_t w0 = *(volatile uint32_t *)(e + 0);
    uint32_t w4 = *(volatile uint32_t *)(e + 4);
    uint64_t cb = *(volatile uint64_t *)(e + 0x10);
    uint64_t cx = *(volatile uint64_t *)(e + 0x18);
    uintptr_t cb_s = (uintptr_t)cb;
#if __has_feature(ptrauth_calls)
    cb_s = (uintptr_t)ptrauth_strip((void *)cb, ptrauth_key_asia);
#endif
    dlog("TIMEOUT621_ENT w0=0x%08x op=0x%04x x6=0x%04x e0=0x%02x e1=0x%02x s0=0x%02x s1=0x%02x cb_off=0x%llx ctx=%p",
         w0, w4 & 0xffff, (w4 >> 16) & 0xffff,
         (unsigned)e[8], (unsigned)e[9], (unsigned)e[10], (unsigned)e[11],
         (unsigned long long)(cb_s - g_base), (void *)cx);
}

extern void timeout_hook(void);
__attribute__((used)) uintptr_t timeout_resume_addr;
__asm__(
    ".text\n"
    ".align 2\n"
    ".globl _timeout_hook\n"
    "_timeout_hook:\n"
    "  pacibsp\n"
    "  sub sp, sp, #0x60\n"
    "  stp x20, x19, [sp, #0x40]\n"
    "  stp x29, x30, [sp, #0x50]\n"
    "  add x29, sp, #0x50\n"
    "  stp x0, x1, [sp, #0x00]\n"
    "  bl _timeout_log\n"
    "  ldp x0, x1, [sp, #0x00]\n"
    "  add sp, sp, #0x40\n"
    "  adrp x16, _timeout_resume_addr@PAGE\n"
    "  ldr x16, [x16, _timeout_resume_addr@PAGEOFF]\n"
    "  br x16\n"
);

static void install_timeout_hook(uintptr_t base)
{
    uint64_t fn = (uint64_t)(uintptr_t)&timeout_hook;
    timeout_resume_addr = base + 0x2585d8ULL;
    dlog("timeout hook installed fn=%p resume=%p", (void *)fn, (void *)timeout_resume_addr);
    patch_text_u32(base, 0x2585c8ULL, 0x58000050U, "to_ldr_x16");
    patch_text_u32(base, 0x2585ccULL, 0xd61f0200U, "to_br_x16");
    patch_text_u32(base, 0x2585d0ULL, (uint32_t)(fn & 0xffffffffULL), "to_fn_lo");
    patch_text_u32(base, 0x2585d4ULL, (uint32_t)(fn >> 32), "to_fn_hi");
}

static void install_ee_hook(uintptr_t base)
{
    uint64_t fn = (uint64_t)(uintptr_t)&ee_hook;
    ee_target_addr = base + 0x220e8ULL;
    dlog("ee hook installed fn=%p target=%p", (void *)fn, (void *)ee_target_addr);
    patch_text_u32(base, 0x221f8ULL, 0x58000050U, "ee_ldr_x16");
    patch_text_u32(base, 0x221fcULL, 0xd61f0200U, "ee_br_x16");
    patch_text_u32(base, 0x22200ULL, (uint32_t)(fn & 0xffffffffULL), "ee_fn_lo");
    patch_text_u32(base, 0x22204ULL, (uint32_t)(fn >> 32), "ee_fn_hi");
}

static void install_enq_hook(uintptr_t base)
{
    uint64_t fn = (uint64_t)(uintptr_t)&enq_hook;
    enq_resume_addr = base + 0x1ecacULL;
    dlog("enq hook installed fn=%p resume=%p", (void *)fn, (void *)enq_resume_addr);
    patch_text_u32(base, 0x1ec8cULL, 0x58000050U, "enq_ldr_x16");
    patch_text_u32(base, 0x1ec90ULL, 0xd61f0200U, "enq_br_x16");
    patch_text_u32(base, 0x1ec94ULL, (uint32_t)(fn & 0xffffffffULL), "enq_fn_lo");
    patch_text_u32(base, 0x1ec98ULL, (uint32_t)(fn >> 32), "enq_fn_hi");
}

static void install_vscdone_hook(uintptr_t base)
{
    uint64_t fn = (uint64_t)(uintptr_t)&vscdone_hook;
    vscdone_resume_addr = base + 0x225dcULL;
    dlog("vscdone hook installed fn=%p resume=%p", (void *)fn, (void *)vscdone_resume_addr);
    patch_text_u32(base, 0x225c8ULL, 0x58000050U, "vsc_ldr_x16");
    patch_text_u32(base, 0x225ccULL, 0xd61f0200U, "vsc_br_x16");
    patch_text_u32(base, 0x225d0ULL, (uint32_t)(fn & 0xffffffffULL), "vsc_fn_lo");
    patch_text_u32(base, 0x225d4ULL, (uint32_t)(fn >> 32), "vsc_fn_hi");
}
/* ---------------- text patches (BT_DEVICE_ADDRESS / serial check) ---------------- */
static int patch_text_u32(uintptr_t base, uint64_t off, uint32_t val, const char *name)
{
    uintptr_t addr = base + (uintptr_t)off;
    size_t ps = (size_t)sysconf(_SC_PAGESIZE);
    uintptr_t page = addr & ~(uintptr_t)(ps - 1);
    kern_return_t kr = vm_protect(mach_task_self(), (vm_address_t)page, (vm_size_t)ps, FALSE,
                                  VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY);
    if (kr != KERN_SUCCESS) {
        dlog("patch %s vm_protect(copy)=%d, trying mprotect", name, (int)kr);
        if (mprotect((void *)page, ps, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
            dlog("patch %s mprotect failed: %s", name, strerror(errno));
            return -1;
        }
    }
    volatile uint32_t *slot = (volatile uint32_t *)addr;
    uint32_t old = *slot;
    *slot = val;
    __builtin___clear_cache((char *)addr, (char *)(addr + 4));
    kr = vm_protect(mach_task_self(), (vm_address_t)page, (vm_size_t)ps, FALSE,
                    VM_PROT_READ | VM_PROT_EXECUTE);
    dlog("patch %s @%p old=0x%08x new=0x%08x restore_kr=%d", name, (void *)addr, old, val, (int)kr);
    return 0;
}

/* ---------------- manual power-init trigger (run127 diagnostic) ---------------- */
static void *g_trig_obj = NULL;

static uint64_t call_blt_u64(uint64_t off)
{
    uint64_t raw = sign_ia(g_base + (uintptr_t)off);
    uint64_t (*fn)(void) = NULL;
    memcpy(&fn, &raw, sizeof(fn));
    return fn();
}

static void call_blt_void0(uint64_t off)
{
    uint64_t raw = sign_ia(g_base + (uintptr_t)off);
    void (*fn)(void) = NULL;
    memcpy(&fn, &raw, sizeof(fn));
    fn();
}

static void call_blt_void1(uint64_t off, void *arg)
{
    uint64_t raw = sign_ia(g_base + (uintptr_t)off);
    void (*fn)(void *) = NULL;
    memcpy(&fn, &raw, sizeof(fn));
    fn(arg);
}

static int call_blt_int1(uint64_t off, void *arg)
{
    uint64_t raw = sign_ia(g_base + (uintptr_t)off);
    int (*fn)(void *) = NULL;
    memcpy(&fn, &raw, sizeof(fn));
    return fn(arg);
}

static void log_real(const char *tag, void *real)
{
    if (!real) { dlog("REAL[%s]: null", tag); return; }
    volatile unsigned char *b = (volatile unsigned char *)real;
    dlog("REAL[%s]: obj=%p vptr=%p state70=%u b74=%u b75=%u b76=%u q78=%p q80=%p q88=%p",
         tag, real, *(void **)real, *(volatile unsigned *)(b + 0x70), b[0x74], b[0x75], b[0x76],
         *(void **)(b + 0x78), *(void **)(b + 0x80), *(void **)(b + 0x88));
}

static void *bt_fake_trigger(void)
{
    void *obj = NULL;
    if (posix_memalign(&obj, 64, 0x400) != 0 || !obj) {
        dlog("TRIGGER: posix_memalign failed");
        return NULL;
    }
    memset(obj, 0, 0x400);
    g_trig_obj = obj;
    dlog("TRIGGER: calling classA ctor obj=%p", obj);
    call_blt_void1(0x58065cULL, obj);
    dlog("TRIGGER: ctor returned vptr=%p vptr2=%p state70=%u",
         *(void **)obj, *(void **)((char *)obj + 8), *(unsigned *)((char *)obj + 0x70));
    uint64_t qw = call_blt_u64(0x181b4ULL);
    void *dq = NULL;
    if (qw) memcpy(&dq, (void *)((uintptr_t)qw + 8), sizeof(dq));
    dlog("TRIGGER: root queue wrapper=0x%llx queue=%p", (unsigned long long)qw, dq);
    dlog("TRIGGER: calling slot0 0x100580750");
    call_blt_void1(0x580750ULL, obj);
    dlog("TRIGGER: slot0 returned; sleeping 1s");
    sleep(1);
    dlog("TRIGGER: +1s state70=%u b74=%u b75=%u sock=%d reader=%d ch=%p/%p/%p",
         *(unsigned *)((char *)obj + 0x70), *(unsigned char *)((char *)obj + 0x74),
         *(unsigned char *)((char *)obj + 0x75), g_sock, g_reader_started,
         (void *)g_ch[0], (void *)g_ch[1], (void *)g_ch[2]);
    if (*(unsigned *)((char *)obj + 0x70) == 2) {
        dlog("TRIGGER: queued block did not run, calling 0x1005807e4 directly");
        call_blt_void1(0x5807e4ULL, obj);
        dlog("TRIGGER: direct 0x1005807e4 returned state70=%u",
             *(unsigned *)((char *)obj + 0x70));
    }
    sleep(1);
    dlog("TRIGGER: +2s state70=%u b74=%u b75=%u g_sock=%d reader=%d ch=%p/%p/%p",
         *(unsigned *)((char *)obj + 0x70), *(unsigned char *)((char *)obj + 0x74),
         *(unsigned char *)((char *)obj + 0x75), g_sock, g_reader_started,
         (void *)g_ch[0], (void *)g_ch[1], (void *)g_ch[2]);
    sleep(3);
    dlog("TRIGGER: done +5s state70=%u b74=%u b75=%u g_sock=%d reader=%d tx=%lu rx=%lu ch=%p/%p/%p",
         *(unsigned *)((char *)obj + 0x70), *(unsigned char *)((char *)obj + 0x74),
         *(unsigned char *)((char *)obj + 0x75), g_sock, g_reader_started, g_tx_pkts, g_rx_pkts,
         (void *)g_ch[0], (void *)g_ch[1], (void *)g_ch[2]);
    return obj;
}

static void obs_dump_hci(const char *tag)
{
    volatile uint8_t *p = (volatile uint8_t *)(g_base + 0xb4ad20U);
    unsigned inflight = p[0];
    unsigned pend = *(volatile uint32_t *)(g_base + 0xb4ad24U);
    volatile uint8_t *creditp = (volatile uint8_t *)(g_base + 0xbb96f9U);
    unsigned credit = *creditp;
    void *arr = *(void * volatile *)(g_base + 0xb4ad30U);
    unsigned op0 = 0;
    if (arr) op0 = *(volatile uint16_t *)((char *)arr + 0x14);
    uint64_t chip = call_blt_u64(0xa4f08ULL);
    void *chipv = chip ? *(void * volatile *)(uintptr_t)chip : NULL;
    dlog("HCI[%s]: inflight=%u pend=%u credit=%u arr=%p op0=0x%x chip=%p chipvt=%p",
         tag, inflight, pend, credit, arr, op0, (void *)(uintptr_t)chip, chipv);
    if (chip) {
        char qbuf[512]; int qn = 0;
        for (int j = 0; j < 12; j++) {
            uint64_t q = *(volatile uint64_t *)(uintptr_t)(chip + (unsigned)j * 8);
            qn += snprintf(qbuf + qn, sizeof(qbuf) - (size_t)qn, "%s%016llx",
                           j ? " " : "", (unsigned long long)q);
        }
        dlog("CHIP[%s]: %s", tag, qbuf);
    }
    if (chipv) {
        char vbuf[512]; int vn = 0;
        for (int j = 0; j < 12; j++) {
            uint64_t q = *(volatile uint64_t *)((char *)chipv + (unsigned)j * 8);
            vn += snprintf(vbuf + vn, sizeof(vbuf) - (size_t)vn, "%s%p",
                           j ? " " : "", (void *)(uintptr_t)q);
        }
        dlog("CHIPVT[%s]: %s", tag, vbuf);
    }
}

static void obs_dump_threads(const char *tag)
{
    thread_act_array_t ths = NULL;
    mach_msg_type_number_t n = 0;
    kern_return_t kr = task_threads(mach_task_self(), &ths, &n);
    if (kr != KERN_SUCCESS) {
        dlog("THREADS[%s]: task_threads kr=%d", tag, kr);
        return;
    }
    dlog("THREADS[%s]: n=%u", tag, n);
    for (unsigned i = 0; i < n && i < 20; i++) {
        arm_thread_state64_t ts;
        mach_msg_type_number_t cnt = ARM_THREAD_STATE64_COUNT;
        if (thread_get_state(ths[i], ARM_THREAD_STATE64, (thread_state_t)&ts, &cnt) == KERN_SUCCESS) {
            uint64_t pc = (uint64_t)(uintptr_t)arm_thread_state64_get_pc(ts) & 0x0000ffffffffffffULL;
            uint64_t lr = (uint64_t)(uintptr_t)arm_thread_state64_get_lr(ts) & 0x0000ffffffffffffULL;
            uint64_t sp = (uint64_t)(uintptr_t)arm_thread_state64_get_sp(ts);
            dlog("TH[%u]: pc=%p off=%lld lr=%p lroff=%lld sp=%p",
                 i, (void *)(uintptr_t)pc,
                 (long long)(pc >= (uint64_t)g_base && pc < (uint64_t)g_base + 0x2000000ULL ? pc - (uint64_t)g_base : -1),
                 (void *)(uintptr_t)lr,
                 (long long)(lr >= (uint64_t)g_base && lr < (uint64_t)g_base + 0x2000000ULL ? lr - (uint64_t)g_base : -1),
                 (void *)(uintptr_t)sp);
        }
        mach_port_deallocate(mach_task_self(), ths[i]);
    }
    vm_deallocate(mach_task_self(), (vm_address_t)ths, (vm_size_t)n * sizeof(thread_t));
}

static void *bt_trigger_main(void *arg)
{
    (void)arg;
    sleep(3);
    dlog("OBSERVER: start (run139: timer-wheel RX pump (run142: fast 0/100ms pacing) + stack scan)");
    void *last_real = (void *)1;
    unsigned last_st = 0xffffffffu;
    int last_sock = -2, last_reader = -1;
    unsigned long last_tx = ~0UL, last_rx = ~0UL;
    void *last_tq = (void *)1;
    for (int i = 0; i < 150; i++) {
        void *tqv = *(void * volatile *)(g_base + 0xb585c8ULL);
        void *real = *(void * volatile *)(g_base + 0xb3cb90U);
        unsigned st = real ? *(volatile unsigned *)((char *)real + 0x70) : 0;
        int changed = (real != last_real) || (st != last_st) || (g_sock != last_sock) ||
                      (g_reader_started != last_reader) || (g_tx_pkts != last_tx) || (g_rx_pkts != last_rx) ||
                      (tqv != last_tq);
        if (!__atomic_load_n(&g_pump_ever, __ATOMIC_ACQUIRE)) {
            int qc = __atomic_load_n(&g_rxq_count, __ATOMIC_ACQUIRE);
            if (tqv && qc > 0 && i < 14) {
                int ok = schedule_rx_pump(0);
                dlog("OBS: arm attempt i=%d tq=%p qc=%d armed=%d", i, tqv, qc, ok);
            }
        }
        if (changed || (i % 10 == 0)) {
            dlog("OBS[%d]: real=%p state70=%u sock=%d reader=%d tx=%lu rx=%lu tq=%p qc=%d ch=%p/%p/%p",
                 i, real, st, g_sock, g_reader_started, g_tx_pkts, g_rx_pkts, tqv,
                 __atomic_load_n(&g_rxq_count, __ATOMIC_ACQUIRE),
                 (void *)g_ch[0], (void *)g_ch[1], (void *)g_ch[2]);
            if (real) {
                dlog("REALOBJ[%d]: %p %p %p %p %p %p %p %p %p %p %p %p",
                     i,
                     *(void * volatile *)((char *)real + 0x00), *(void * volatile *)((char *)real + 0x08),
                     *(void * volatile *)((char *)real + 0x10), *(void * volatile *)((char *)real + 0x18),
                     *(void * volatile *)((char *)real + 0x20), *(void * volatile *)((char *)real + 0x28),
                     *(void * volatile *)((char *)real + 0x30), *(void * volatile *)((char *)real + 0x38),
                     *(void * volatile *)((char *)real + 0x40), *(void * volatile *)((char *)real + 0x48),
                     *(void * volatile *)((char *)real + 0x50), *(void * volatile *)((char *)real + 0x58));
                obs_dump_hci("chg");
                if (i >= 6) obs_dump_threads("chg");
            }
            last_real = real; last_st = st; last_sock = g_sock; last_reader = g_reader_started;
            last_tx = g_tx_pkts; last_rx = g_rx_pkts; last_tq = tqv;
        }
        sleep(2);
    }
    dlog("OBSERVER: done");
    return NULL;
}

/* ---------------- constructor ---------------- */
static uintptr_t find_bluetoothd_base(void)
{
    uint32_t n = _dyld_image_count();
    for (uint32_t i = 0; i < n; i++) {
        const char *name = _dyld_get_image_name(i);
        if (name && strstr(name, "bluetoothd")) {
            return (uintptr_t)_dyld_get_image_header(i);
        }
    }
    if (n > 0) return (uintptr_t)_dyld_get_image_header(0);
    return 0;
}

__attribute__((constructor))
static void btvirt_ctor(void)
{
    dlog_init();
    uintptr_t base = find_bluetoothd_base();
    g_base = base;
    dlog("ctor: pid=%d base=%p BT_HCI_TRANSPORT=%s uid=%d euid=%d", getpid(), (void *)base,
         getenv("BT_HCI_TRANSPORT") ? getenv("BT_HCI_TRANSPORT") : "(null)", getuid(), geteuid());
    if (!base) return;
    if (base >= (uintptr_t)0x100000000ULL) {
        patch_auth_got(base, BT_BASE_OFF_GOT_EXIT, "__exit");
        patch_auth_got(base, BT_BASE_OFF_GOT__EXIT, "_exit");
        install_fatal_hook(base);
        install_step_hook(base);
        install_finish_hook(base);
        install_ee_hook(base);
        install_enq_hook(base);
        install_vscdone_hook(base);
        install_timeout_hook(base);
        /* iOS 26 bluetoothd zeroes the MAC array right after sscanf(BT_DEVICE_ADDRESS). */
        patch_text_u32(base, BT_BASE_OFF_MAC_ZERO0, 0xd503201fU, "mac_zero0_nop");
        patch_text_u32(base, BT_BASE_OFF_MAC_ZERO1, 0xd503201fU, "mac_zero1_nop");
        /* No /dev/cu.bluetooth nor device-tree node on raphael: skip the serial/DT check. */
        patch_text_u32(base, BT_BASE_OFF_SERIAL_BR, 0x1400001bU, "serial_check_bypass");
        /* Make platform getter 0x1000a4ae8 always return 0xa (VM), so bluetoothd's VM path
           (and VM chipset object factory) is selected instead of unknown platform 3. */
        patch_text_u32(base, 0x0a4ae8ULL, 0x52800140U, "platform_getter_vm_mov_w0_0xa");
        patch_text_u32(base, 0x0a4aecULL, 0xd65f03c0U, "platform_getter_vm_ret");
        /* 0x581558 checks CBStackControllerCPP::isVM() (vtable+0x118) and branches to the real
           chipset boot path at 0x581680 when it returns 0. NOP the CBZ so it always takes the
           VM branch (which then checks platform==0xa, satisfied by the getter patch above). */
        patch_text_u32(base, 0x5815b8ULL, 0xd503201fU, "isvm_check_cbz_nop");
        patch_text_u32(base, 0x58084cULL, 0xd503201fU, "pwrinit_force_success_tbz_nop");
    }
    uint64_t cbs[5];
    cbs[0] = sign_ia((uintptr_t)&cb_init);
    cbs[1] = sign_ia((uintptr_t)&cb_create);
    cbs[2] = sign_ia((uintptr_t)&cb_release);
    cbs[3] = sign_ia((uintptr_t)&cb_send);
    cbs[4] = sign_ia((uintptr_t)&cb_check);
    uint64_t *table = (uint64_t *)(base + BT_BASE_OFF_TABLE);
    for (int i = 0; i < 5; i++) table[i] = cbs[i];
    uint64_t regbits = sign_ia(base + BT_BASE_OFF_REGS);
    int (*reg_fn)(uint64_t *) = NULL;
    memcpy(&reg_fn, &regbits, sizeof(reg_fn));
    int rc = reg_fn(cbs);
    dlog("ctor: callback table patched @%p, registerCBs rc=%d", (void *)table, rc);
    pthread_t tth;
    if (pthread_create(&tth, NULL, bt_trigger_main, NULL) == 0) {
        pthread_detach(tth);
        dlog("ctor: trigger thread started");
    } else {
        dlog("ctor: trigger thread create failed");
    }
}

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
    uintptr_t raw = 0;
    memcpy(&raw, (const void *)((const char *)block + 0x10), sizeof(raw));
    read_invoke_fn fn = NULL;
    memcpy(&fn, &raw, sizeof(fn));
    if (g_rx_pkts <= 60) dlog("DELIVER ch%d len=%u block=%p raw=%p", idx, plen, block, (void *)raw);
    fn(block, 0, payload, plen);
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
    dlog("cb1 create cfg_type=%u idx=%d handle=%p read=%p status=%p write=%p",
         typ, idx, (void *)ch, ch->read_block, ch->status_block, ch->write_block);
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

static void call_blt_void1(uint64_t off, void *arg)
{
    uint64_t raw = sign_ia(g_base + (uintptr_t)off);
    void (*fn)(void *) = NULL;
    memcpy(&fn, &raw, sizeof(fn));
    fn(arg);
}

static void *bt_trigger_main(void *arg)
{
    (void)arg;
    sleep(5);
    dlog("TRIGGER: awake, reading VM/platform globals");
    volatile uint32_t *pf = (volatile uint32_t *)(g_base + 0xb4a810U);
    volatile uint32_t *chip = (volatile uint32_t *)(g_base + 0xb3dc08U);
    dlog("TRIGGER: pre raw flag=0x%08x platform=0x%08x", *pf, *chip);
    uint64_t pr = call_blt_u64(0x0a4ae8ULL);
    dlog("TRIGGER: 0x1000a4ae8 -> 0x%llx (post flag=0x%08x platform=0x%08x)",
         (unsigned long long)pr, *pf, *chip);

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
    sleep(4);
    dlog("TRIGGER: done +5s state70=%u b74=%u b75=%u g_sock=%d reader=%d tx=%lu rx=%lu ch=%p/%p/%p",
         *(unsigned *)((char *)obj + 0x70), *(unsigned char *)((char *)obj + 0x74),
         *(unsigned char *)((char *)obj + 0x75), g_sock, g_reader_started, g_tx_pkts, g_rx_pkts,
         (void *)g_ch[0], (void *)g_ch[1], (void *)g_ch[2]);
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
        /* iOS 26 bluetoothd zeroes the MAC array right after sscanf(BT_DEVICE_ADDRESS). */
        patch_text_u32(base, BT_BASE_OFF_MAC_ZERO0, 0xd503201fU, "mac_zero0_nop");
        patch_text_u32(base, BT_BASE_OFF_MAC_ZERO1, 0xd503201fU, "mac_zero1_nop");
        /* No /dev/cu.bluetooth nor device-tree node on raphael: skip the serial/DT check. */
        patch_text_u32(base, BT_BASE_OFF_SERIAL_BR, 0x1400001bU, "serial_check_bypass");
        /* Platform id is 3 (not 0xa): force class-A async power init to take the success path. */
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

/*
 * btpmem: WCN3990 Bluetooth bring-up from userland (/dev/pmem), no tty.
 * Programs GCC / TLMM / QUPv3 GENI UART (SE3 of QUP wrap2 @ 0xc8c000) directly,
 * then runs the same HCI init sequence that bt_probe6 verified under TWRP.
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
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <signal.h>

/* ---- /dev/pmem (same ABI as phone/wifi/pmem.h) ---- */
struct pmem_rpmh {
    char res[16];
    uint32_t n;
    uint32_t offset[4];
    uint32_t value[4];
};
#define PMEM_RPMH _IOW('P', 5, struct pmem_rpmh)
static int pm_fd = -1;
static int log_fd = -1;

static void logmsg(const char *fmt, ...)
{
    char buf[1024];
    int n = 0;
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    n += snprintf(buf + n, sizeof(buf) - n, "[%02d:%02d:%02d] ", tm.tm_hour, tm.tm_min, tm.tm_sec);
    va_list ap;
    va_start(ap, fmt);
    n += vsnprintf(buf + n, sizeof(buf) - n, fmt, ap);
    va_end(ap);
    if (n > (int)sizeof(buf) - 2) n = (int)sizeof(buf) - 2;
    buf[n++] = '\n';
    if (log_fd >= 0) { ssize_t w = write(log_fd, buf, n); (void)w; fsync(log_fd); }
    ssize_t w2 = write(1, buf, n); (void)w2;
}

static uint32_t pm_rd32(uint64_t pa)
{
    uint32_t v = 0xdeadbeef;
    ssize_t n = pread(pm_fd, &v, 4, (off_t)pa);
    if (n != 4) return 0xdeadbeef;
    return v;
}
static void pm_wr32(uint64_t pa, uint32_t v)
{
    ssize_t n = pwrite(pm_fd, &v, 4, (off_t)pa);
    (void)n;
}
static int pm_rpmh(const char *res, unsigned n, const uint32_t *off, const uint32_t *val)
{
    struct pmem_rpmh r;
    memset(&r, 0, sizeof(r));
    snprintf(r.res, sizeof(r.res), "%s", res);
    r.n = n;
    for (unsigned i = 0; i < n && i < 4; i++) { r.offset[i] = off[i]; r.value[i] = val[i]; }
    return ioctl(pm_fd, PMEM_RPMH, &r) < 0 ? errno : 0;
}
static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ---- hardware constants ---- */
#define GCC_BASE        0x00100000ULL
#define TLMM_EAST_BASE  0x03500000ULL
#define QUP2_BASE       0x00cc0000ULL
#define SE_BASE         0x00c8c000ULL

/* GCC */
#define GCC_WRAP2_S3_RCG_CMD    (GCC_BASE + 0x1e4d8)
#define GCC_WRAP2_S3_RCG_CFG    (GCC_BASE + 0x1e4dc)
#define GCC_WRAP2_S3_RCG_M      (GCC_BASE + 0x1e4e0)
#define GCC_WRAP2_S3_RCG_N      (GCC_BASE + 0x1e4e4)
#define GCC_WRAP2_S3_RCG_D      (GCC_BASE + 0x1e4e8)
#define GCC_WRAP2_S3_HALT       (GCC_BASE + 0x1e4d4)
#define GCC_WRAP2_M_AHB_HALT    (GCC_BASE + 0x1e004)
#define GCC_WRAP2_S_AHB_HALT    (GCC_BASE + 0x1e008)
#define GCC_WRAP2_VOTE          (GCC_BASE + 0x52014)

/* GENI registers (offset from SE_BASE) */
#define R_GENI_FORCE_DEFAULT    0x20
#define R_GENI_OUTPUT_CTRL      0x24
#define R_GENI_CGC_CTRL         0x28
#define R_SE_GENI_STATUS        0x40
#define R_SER_M_CLK_CFG         0x48
#define R_SER_S_CLK_CFG         0x4c
#define R_GENI_FW_S_REVISION_RO 0x6c
#define R_GENI_S_CMD_CTRL       0x634
#define R_GENI_S_IRQ_STATUS     0x640
#define R_GENI_S_IRQ_EN         0x644
#define R_GENI_S_IRQ_CLEAR      0x648
#define R_GENI_BYTE_GRAN        0x254
#define R_GENI_DMA_MODE_EN      0x258
#define R_SE_UART_TX_TRANS_CFG  0x25c
#define R_TX_PACKING_CFG0       0x260
#define R_TX_PACKING_CFG1       0x264
#define R_SE_UART_TX_WORD_LEN   0x268
#define R_TX_STOP_BIT_LEN       0x26c
#define R_TX_TRANS_LEN          0x270
#define R_SE_UART_RX_TRANS_CFG  0x280
#define R_RX_PACKING_CFG0       0x284
#define R_RX_PACKING_CFG1       0x288
#define R_SE_UART_RX_WORD_LEN   0x28c
#define R_RX_STALE_CNT          0x294
#define R_SE_UART_TX_PARITY     0x2a4
#define R_SE_UART_RX_PARITY     0x2a8
#define R_SE_UART_MANUAL_RFR    0x2ac
#define R_SE_UART_LOOPBACK      0x22c
#define R_M_CMD0                0x600
#define R_M_CMD_CTRL            0x604
#define R_M_IRQ_STATUS          0x610
#define R_M_IRQ_EN              0x614
#define R_M_IRQ_CLEAR           0x618
#define R_S_CMD0                0x630
#define R_S_CMD_CTRL            0x634
#define R_S_IRQ_STATUS          0x640
#define R_S_IRQ_EN              0x644
#define R_S_IRQ_CLEAR           0x648
#define R_TX_FIFO0              0x700
#define R_RX_FIFO0              0x780
#define R_TX_FIFO_STATUS        0x800
#define R_RX_FIFO_STATUS        0x804
#define R_TX_WATERMARK          0x80c
#define R_RX_WATERMARK          0x810
#define R_RX_RFR_WATERMARK      0x814
#define R_SE_GENI_IOS           0x908
#define R_SE_GSI_EVENT_EN       0xe18
#define R_SE_IRQ_EN             0xe1c
#define R_SE_HW_PARAM_0         0xe24
#define R_SE_HW_PARAM_1         0xe28
#define R_SE_DMA_GENERAL_CFG    0xe30
#define R_DMA_TX_IRQ_CLR        0xc44
#define R_DMA_RX_IRQ_CLR        0xd44

#define se_rd(off)      pm_rd32(SE_BASE + (off))
#define se_wr(off, v)   pm_wr32(SE_BASE + (off), (v))

#define M_CMD_DONE_EN    (1u << 0)
#define M_CMD_CANCEL_EN  (1u << 4)
#define M_CMD_ABORT_EN   (1u << 5)
#define S_CMD_CANCEL_EN  (1u << 4)
#define S_CMD_ABORT_EN   (1u << 5)
#define M_ACTIVE         (1u << 0)
#define S_ACTIVE         (1u << 12)
#define S_RX_FIFO_WATERMARK_EN (1u << 26)
#define S_RX_FIFO_LAST_EN (1u << 27)

static uint32_t tx_depth = 16, rx_depth = 16;
static int g_baud = 0, g_cts = 0;

static void dump_state(const char *tag)
{
    logmsg("[%s] wrapper HW_VER=%08x SE status=%08x ios=%08x fwrev=%08x",
           tag, pm_rd32(QUP2_BASE + 4), se_rd(R_SE_GENI_STATUS), se_rd(R_SE_GENI_IOS),
           se_rd(R_GENI_FW_S_REVISION_RO));
    logmsg("[%s] M_irq=%08x M_en=%08x S_irq=%08x S_en=%08x txfs=%08x rxfs=%08x",
           tag, se_rd(R_M_IRQ_STATUS), se_rd(R_M_IRQ_EN), se_rd(R_S_IRQ_STATUS),
           se_rd(R_S_IRQ_EN), se_rd(R_TX_FIFO_STATUS), se_rd(R_RX_FIFO_STATUS));
    logmsg("[%s] GCC vote=%08x s3cmd=%08x s3cfg=%08x s3m=%08x s3n=%08x s3d=%08x halt=%08x/%08x/%08x",
           tag, pm_rd32(GCC_WRAP2_VOTE), pm_rd32(GCC_WRAP2_S3_RCG_CMD),
           pm_rd32(GCC_WRAP2_S3_RCG_CFG), pm_rd32(GCC_WRAP2_S3_RCG_M),
           pm_rd32(GCC_WRAP2_S3_RCG_N), pm_rd32(GCC_WRAP2_S3_RCG_D),
           pm_rd32(GCC_WRAP2_S3_HALT), pm_rd32(GCC_WRAP2_M_AHB_HALT),
           pm_rd32(GCC_WRAP2_S_AHB_HALT));
    logmsg("[%s] TLMM cfg 43=%08x 44=%08x 45=%08x 46=%08x",
           tag, pm_rd32(TLMM_EAST_BASE + 43ULL * 0x1000), pm_rd32(TLMM_EAST_BASE + 44ULL * 0x1000),
           pm_rd32(TLMM_EAST_BASE + 45ULL * 0x1000), pm_rd32(TLMM_EAST_BASE + 46ULL * 0x1000));
}

static void bt_power_on(void)
{
    static const struct { const char *res; uint32_t mv; } ldo[] = {
        { "ldoa1", 752 }, { "ldoa7", 1800 }, { "ldoc2", 1304 }, { "ldoc11", 3312 },
    };
    for (unsigned i = 0; i < sizeof(ldo) / sizeof(ldo[0]); i++) {
        uint32_t off[3] = { 0, 8, 4 }, val[3] = { ldo[i].mv, 7, 1 };
        int rc = pm_rpmh(ldo[i].res, 3, off, val);
        logmsg("power: %s %u mV on -> %d", ldo[i].res, ldo[i].mv, rc);
    }
    uint32_t off[1] = { 4 }, val[1] = { 1 };
    int rc = pm_rpmh("rfclka2", 1, off, val);
    logmsg("power: rfclka2 on -> %d", rc);
}

static void bt_pinmux(void)
{
    /* CTS(gpio43)/RX(gpio46): qup13 mux=1, 2mA, no pull -> 0x4
     * RTS(gpio44): pull-down(1) -> 0x5; TX(gpio45): pull-up(3) -> 0x7 */
    pm_wr32(TLMM_EAST_BASE + 43ULL * 0x1000, 0x4);
    pm_wr32(TLMM_EAST_BASE + 44ULL * 0x1000, 0x5);
    pm_wr32(TLMM_EAST_BASE + 45ULL * 0x1000, 0x7);
    pm_wr32(TLMM_EAST_BASE + 46ULL * 0x1000, 0x4);
}

static void gcc_enable(void)
{
    uint32_t v = pm_rd32(GCC_WRAP2_VOTE);
    v |= (1u << 2) | (1u << 1) | (1u << 7);
    pm_wr32(GCC_WRAP2_VOTE, v);
    __sync_synchronize();
}

static void gcc_set_se_clk(uint32_t m, uint32_t n)
{
    uintptr_t cmd = (uintptr_t)GCC_WRAP2_S3_RCG_CMD;
    uint32_t c = pm_rd32(cmd);
    if (c & 0x80000000u) {
        pm_wr32(cmd, c | 2u);
    }
    for (int i = 0; i < 200; i++) {
        c = pm_rd32(cmd);
        if (!(c & 0x80000000u)) break;
        usleep(10);
    }
    pm_wr32(GCC_WRAP2_S3_RCG_M, m & 0xffff);
    pm_wr32(GCC_WRAP2_S3_RCG_N, (~(n - m)) & 0xffff);
    pm_wr32(GCC_WRAP2_S3_RCG_D, (~n) & 0xffff);
    uint32_t cfg = pm_rd32(GCC_WRAP2_S3_RCG_CFG);
    cfg &= ~(0x1fu | (0x7u << 8) | (0x3u << 12) | (1u << 20));
    cfg |= 1u | (6u << 8) | (2u << 12); /* GPLL0_OUT_EVEN(6), prediv=1, dual-edge */
    pm_wr32(GCC_WRAP2_S3_RCG_CFG, cfg);
    pm_wr32(cmd, pm_rd32(cmd) | 1u);
    int ok = 0;
    for (int i = 0; i < 500; i++) {
        if (!(pm_rd32(cmd) & 1u)) { ok = 1; break; }
        usleep(10);
    }
    logmsg("gcc: set se clk m=%u n=%u ok=%d cmd=%08x cfg=%08x", m, n, ok, pm_rd32(cmd), pm_rd32(GCC_WRAP2_S3_RCG_CFG));
}

/* ---- GENI FIFO-mode UART ---- */
static uint32_t rxbuf[4096];
static int rxlen = 0;

static void rx_append_bytes(const unsigned char *b, int n)
{
    for (int i = 0; i < n; i++) {
        if (rxlen < (int)sizeof(rxbuf)) rxbuf[rxlen++] = b[i];
    }
}

static int rx_poll_raw(unsigned char *out, int maxout)
{
    int got = 0;
    for (;;) {
        uint32_t st = se_rd(R_RX_FIFO_STATUS);
        uint32_t wc = st & 0x1ffffffu;
        if (!wc) break;
        uint32_t last = st & 0x80000000u;
        uint32_t valid = (st >> 28) & 7u;
        uint32_t total = 4u * (wc - 1) + ((last && valid) ? valid : 4u);
        if (total > 1024u) total = 1024u;
        uint32_t words = (total + 3u) / 4u;
        for (uint32_t i = 0; i < words; i++) {
            uint32_t w = se_rd(R_RX_FIFO0 + 4u * i);
            for (uint32_t k = 0; k < 4u; k++) {
                uint32_t off = 4u * i + k;
                if (off >= total) break;
                if (out && got < maxout) out[got] = (unsigned char)(w >> (8u * k));
                got++;
            }
        }
    }
    return got;
}

static void rx_pump(void)
{
    unsigned char tmp[1024];
    for (;;) {
        int n = rx_poll_raw(tmp, sizeof(tmp));
        if (n <= 0) break;
        rx_append_bytes(tmp, n);
        if (n < (int)sizeof(tmp)) break;
    }
}

static void drain_rx(int ms, const char *tag)
{
    uint64_t t0 = now_ms();
    int total = 0;
    unsigned char logb[512];
    int logn = 0;
    while ((int)(now_ms() - t0) < ms) {
        unsigned char tmp[512];
        int n = rx_poll_raw(tmp, sizeof(tmp));
        if (n > 0) {
            rx_append_bytes(tmp, n);
            for (int i = 0; i < n && logn < (int)sizeof(logb); i++) logb[logn++] = tmp[i];
            total += n;
        }
        usleep(500);
    }
    logmsg("drain[%s]: total=%d%s", tag, total, logn ? " bytes:" : "");
    if (logn) {
        char line[1600]; int p = 0;
        for (int i = 0; i < logn && p < (int)sizeof(line) - 4; i++) p += snprintf(line + p, sizeof(line) - p, " %02x", logb[i]);
        logmsg("drain[%s]:%s", tag, line);
    }
    /* discard anything drained during non-HCI phases */
    rxlen = 0;
}

static void set_rts(int on)
{
    se_wr(R_SE_UART_MANUAL_RFR, on ? 0u : (0x80000000u | 2u));
    __sync_synchronize();
}

static void geni_stop_s(void)
{
    uint32_t st = se_rd(R_SE_GENI_STATUS);
    if (!(st & S_ACTIVE)) return;
    se_wr(R_S_CMD_CTRL, 1u << 2); /* cancel */
    int done = 0;
    for (int i = 0; i < 200; i++) {
        if (se_rd(R_S_IRQ_STATUS) & S_CMD_CANCEL_EN) { done = 1; break; }
        usleep(100);
    }
    se_wr(R_S_IRQ_CLEAR, 0xffffffffu);
    if (!done && (se_rd(R_SE_GENI_STATUS) & S_ACTIVE)) {
        se_wr(R_S_CMD_CTRL, 1u << 1); /* abort */
        for (int i = 0; i < 200; i++) {
            if (se_rd(R_S_IRQ_STATUS) & S_CMD_ABORT_EN) break;
            usleep(100);
        }
        se_wr(R_S_IRQ_CLEAR, 0xffffffffu);
    }
}

static void geni_start_s(void)
{
    uint32_t sc = se_rd(R_S_CMD0);
    sc &= ~((0x1fu << 27) | 0x07ffffffu);
    sc |= (1u << 27) | 0x80u; /* UART_START_READ | UART_PARAM_RFR_OPEN */
    se_wr(R_S_CMD0, sc);
    uint32_t e = se_rd(R_S_IRQ_EN);
    e |= S_RX_FIFO_WATERMARK_EN | S_RX_FIFO_LAST_EN;
    se_wr(R_S_IRQ_EN, e);
    e = se_rd(R_M_IRQ_EN);
    e |= (1u << 26) | (1u << 27);
    se_wr(R_M_IRQ_EN, e);
}

static void geni_setup(void)
{
    uint32_t fw = se_rd(R_GENI_FW_S_REVISION_RO);
    logmsg("geni: fwrev=%08x proto=%u (2=UART)", fw, (fw >> 8) & 0xff);

    uint32_t hp0 = se_rd(R_SE_HW_PARAM_0), hp1 = se_rd(R_SE_HW_PARAM_1);
    tx_depth = (hp0 >> 16) & 0x3f;
    rx_depth = (hp1 >> 16) & 0x3f;
    if (!tx_depth) tx_depth = 16;
    if (!rx_depth) rx_depth = 16;
    logmsg("geni: hw_param0=%08x hw_param1=%08x tx_depth=%u rx_depth=%u", hp0, hp1, tx_depth, rx_depth);

    geni_stop_s();
    uint32_t st = se_rd(R_SE_GENI_STATUS);
    if (st & M_ACTIVE) {
        se_wr(R_M_CMD_CTRL, 1u << 1);
        for (int i = 0; i < 200; i++) {
            if (se_rd(R_M_IRQ_STATUS) & M_CMD_ABORT_EN) break;
            usleep(100);
        }
    }
    se_wr(R_M_IRQ_CLEAR, 0xffffffffu);
    se_wr(R_S_IRQ_CLEAR, 0xffffffffu);

    /* packing: 8 bits x 4 words per FIFO entry, both directions */
    const uint32_t p0 = 0x4380eu, p1 = 0xc3e0eu;
    se_wr(R_TX_PACKING_CFG0, p0); se_wr(R_TX_PACKING_CFG1, p1);
    se_wr(R_RX_PACKING_CFG0, p0); se_wr(R_RX_PACKING_CFG1, p1);
    se_wr(R_GENI_BYTE_GRAN, 0);

    /* geni_se_init()/io_init()/io_set_mode() as mainline qcom-geni-se.c */
    se_wr(R_SE_GSI_EVENT_EN, 0);
    se_wr(R_M_IRQ_CLEAR, 0xffffffffu);
    se_wr(R_S_IRQ_CLEAR, 0xffffffffu);
    se_wr(R_DMA_TX_IRQ_CLR, 0xffffffffu);
    se_wr(R_DMA_RX_IRQ_CLR, 0xffffffffu);
    se_wr(R_SE_IRQ_EN, 0xffffffffu);

    uint32_t v = se_rd(R_GENI_CGC_CTRL); v |= 0x7fu; se_wr(R_GENI_CGC_CTRL, v);
    v = se_rd(R_SE_DMA_GENERAL_CFG); v |= 0x0fu; se_wr(R_SE_DMA_GENERAL_CFG, v);
    se_wr(R_GENI_OUTPUT_CTRL, 0x7fu);
    se_wr(R_GENI_FORCE_DEFAULT, 1u);

    v = se_rd(R_SE_IRQ_EN); v |= 0x0fu; se_wr(R_SE_IRQ_EN, v);
    v = se_rd(R_GENI_DMA_MODE_EN); v &= ~1u; se_wr(R_GENI_DMA_MODE_EN, v);
    se_wr(R_SE_GSI_EVENT_EN, 0);

    se_wr(R_RX_WATERMARK, rx_depth / 2);
    se_wr(R_RX_RFR_WATERMARK, rx_depth - 2);
    se_wr(R_TX_WATERMARK, 2);

    uint32_t m_en = (0x3fu << 1) | (1u << 22) | (1u << 23) | (1u << 24) | (1u << 25) | (1u << 26) | (1u << 27);
    v = se_rd(R_M_IRQ_EN); v |= m_en; se_wr(R_M_IRQ_EN, v);
    uint32_t s_en = (0x1fu << 1) | (0x1fu << 9) | (1u << 24) | (1u << 25) | (1u << 26) | (1u << 27);
    v = se_rd(R_S_IRQ_EN); v |= s_en; se_wr(R_S_IRQ_EN, v);

    se_wr(R_SE_UART_LOOPBACK, 0);
    se_wr(R_RX_STALE_CNT, 160);
    logmsg("geni: setup done status=%08x dma_mode=%08x cgc=%08x", se_rd(R_SE_GENI_STATUS),
           se_rd(R_GENI_DMA_MODE_EN), se_rd(R_GENI_CGC_CTRL));
}

static void set_baud(int baud, int cts)
{
    geni_stop_s();
    rxlen = 0;
    if (baud == 3000000) gcc_set_se_clk(8, 25);       /* 300MHz*8/25 = 96MHz */
    else gcc_set_se_clk(384, 15625);                  /* 300MHz*384/15625 = 7.3728MHz */
    uint32_t div;
    if (baud == 3000000) div = 1;
    else if (baud == 115200) div = 2;
    else div = 96; /* 2400 */
    uint32_t clkcfg = 1u | (div << 4);
    se_wr(R_SER_M_CLK_CFG, clkcfg);
    se_wr(R_SER_S_CLK_CFG, clkcfg);
    se_wr(R_SE_UART_TX_TRANS_CFG, cts ? 0u : 2u); /* bit1 UART_CTS_MASK */
    se_wr(R_SE_UART_RX_TRANS_CFG, 0u);
    se_wr(R_SE_UART_TX_PARITY, 0u);
    se_wr(R_SE_UART_RX_PARITY, 0u);
    se_wr(R_SE_UART_TX_WORD_LEN, 8u);
    se_wr(R_SE_UART_RX_WORD_LEN, 8u);
    se_wr(R_TX_STOP_BIT_LEN, 0u);
    se_wr(R_SE_UART_LOOPBACK, 0u);
    se_wr(R_RX_STALE_CNT, 160u);
    usleep(1000);
    geni_start_s();
    g_baud = baud; g_cts = cts;
    logmsg("baud: set %d cts=%d div=%u mclk=%08x sclk=%08x txcfg=%08x status=%08x",
           baud, cts, div, se_rd(R_SER_M_CLK_CFG), se_rd(R_SER_S_CLK_CFG),
           se_rd(R_SE_UART_TX_TRANS_CFG), se_rd(R_SE_GENI_STATUS));
}

static int uart_tx(const unsigned char *buf, int len)
{
    uint64_t t0 = now_ms();
    while ((se_rd(R_SE_GENI_STATUS) & M_ACTIVE) && now_ms() - t0 < 300) usleep(50);
    if (se_rd(R_SE_GENI_STATUS) & M_ACTIVE) {
        se_wr(R_M_CMD_CTRL, 1u << 2);
        usleep(100);
        se_wr(R_M_CMD_CTRL, 1u << 1);
        usleep(100);
        se_wr(R_M_IRQ_CLEAR, 0xffffffffu);
    }
    se_wr(R_TX_TRANS_LEN, (uint32_t)len);
    se_wr(R_M_CMD0, (1u << 27));
    int pos = 0;
    t0 = now_ms();
    uint32_t irq = 0;
    while (pos < len) {
        uint32_t wc = se_rd(R_TX_FIFO_STATUS) & 0x0fffffffu;
        uint32_t avail = tx_depth > wc ? tx_depth - wc : 0;
        while (avail-- && pos < len) {
            uint32_t w = 0;
            int chunk = len - pos; if (chunk > 4) chunk = 4;
            for (int k = 0; k < chunk; k++) w |= ((uint32_t)buf[pos + k]) << (8 * k);
            se_wr(R_TX_FIFO0, w);
            pos += chunk;
        }
        irq = se_rd(R_M_IRQ_STATUS);
        if (irq & (M_CMD_DONE_EN | (1u << 2) | (1u << 3) | M_CMD_ABORT_EN)) break;
        if (now_ms() - t0 > 1500) break;
        if (pos < len) usleep(20);
        rx_pump();
    }
    /* wait for command done (all bytes shifted out) */
    t0 = now_ms();
    while (1) {
        irq = se_rd(R_M_IRQ_STATUS);
        if (irq & M_CMD_DONE_EN) break;
        if (irq & ((1u << 2) | (1u << 3) | M_CMD_ABORT_EN)) break;
        if (now_ms() - t0 > 1500) break;
        usleep(50);
        rx_pump();
    }
    se_wr(R_M_IRQ_CLEAR, 0xffffffffu);
    if (!(irq & M_CMD_DONE_EN)) {
        logmsg("uart_tx: no CMD_DONE irq=%08x status=%08x pos=%d/%d txfs=%08x", irq,
               se_rd(R_SE_GENI_STATUS), pos, len, se_rd(R_TX_FIFO_STATUS));
        return -1;
    }
    if (irq & ((1u << 2) | (1u << 3))) logmsg("uart_tx: error irq=%08x", irq);
    return 0;
}

static int wait_ev(int timeout_ms, int want_ev, int want_rtype, int want_opcode,
                   unsigned char *matchpkt, int *matchlen)
{
    uint64_t t0 = now_ms();
    while ((int)(now_ms() - t0) < timeout_ms) {
        rx_pump();
        while (rxlen >= 1) {
            if (rxbuf[0] == 0xfd) { /* HCI_IBS_WAKE_IND from controller -> reply WAKE_ACK 0xfc */
                unsigned char ack = 0xfc;
                logmsg("IBS: WAKE_IND -> WAKE_ACK");
                uart_tx(&ack, 1);
                memmove(rxbuf, rxbuf + 1, (rxlen - 1) * 4); rxlen--; continue;
            }
            if (rxbuf[0] == 0xfe) { /* IBS SLEEP_IND from controller: acknowledge it */
                unsigned char sack = 0xff;
                logmsg("IBS: SLEEP_IND -> SLEEP_ACK (init)");
                uart_tx(&sack, 1);
                memmove(rxbuf, rxbuf + 1, (rxlen - 1) * 4); rxlen--; continue;
            }
            if (rxbuf[0] == 0xfc) { /* stray WAKE_ACK */
                logmsg("IBS: ignore byte %02x", rxbuf[0]);
                memmove(rxbuf, rxbuf + 1, (rxlen - 1) * 4); rxlen--; continue;
            }
            if (rxbuf[0] != 0x04) {
                logmsg("wait_ev: skip byte %02x", rxbuf[0]);
                memmove(rxbuf, rxbuf + 1, (rxlen - 1) * 4); rxlen--; continue;
            }
            if (rxlen < 3) break;
            int plen = (int)(rxbuf[2] & 0xff);
            if (rxlen < 3 + plen) break;
            int pktlen = 3 + plen;
            char line[1200]; int p = 0;
            for (int i = 0; i < pktlen && p < (int)sizeof(line) - 4; i++)
                p += snprintf(line + p, sizeof(line) - p, " %02x", (unsigned)rxbuf[i]);
            logmsg("EV:%s", line);
            int ev = (int)(rxbuf[1] & 0xff), match = 0;
            if (want_ev == 0xff && ev == 0xff && plen >= 2) {
                if (want_rtype < 0 || (int)(rxbuf[4] & 0xff) == want_rtype) match = 1;
            } else if (want_ev == 0x0e && ev == 0x0e && plen >= 4) {
                int op = (int)((rxbuf[4] & 0xff) | ((rxbuf[5] & 0xff) << 8));
                if (want_opcode < 0 || op == want_opcode) match = 1;
            } else if (want_ev < 0) match = 1;
            if (match) {
                if (matchpkt && matchlen) {
                    int cl = pktlen < *matchlen ? pktlen : *matchlen;
                    for (int i = 0; i < cl; i++) matchpkt[i] = (unsigned char)rxbuf[i];
                    *matchlen = cl;
                }
                if (rxlen > pktlen) memmove(rxbuf, rxbuf + pktlen, (rxlen - pktlen) * 4);
                rxlen -= pktlen;
                return 0;
            }
            if (rxlen > pktlen) memmove(rxbuf, rxbuf + pktlen, (rxlen - pktlen) * 4);
            rxlen -= pktlen;
        }
        usleep(1000);
    }
    return -1;
}

static unsigned char *load_file(const char *path, int *plen)
{
    FILE *f = fopen(path, "rb");
    if (!f) { logmsg("fopen %s failed: %s", path, strerror(errno)); return NULL; }
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    unsigned char *p = malloc(sz ? (size_t)sz : 1);
    if (!p || fread(p, 1, (size_t)sz, f) != (size_t)sz) {
        logmsg("read %s failed", path); fclose(f); free(p); return NULL;
    }
    fclose(f); *plen = (int)sz; return p;
}

static int show_cts(const char *tag)
{
    uint32_t ios = se_rd(R_SE_GENI_IOS);
    int cts = !(ios & 2u);
    logmsg("[%s] ios=%08x CTS=%d", tag, ios, cts);
    return cts;
}

static int vendor_tlv_download(const char *name, unsigned char *buf, int size, int dmode, int wait_each)
{
    int off = 0, idx = 0;
    unsigned char pkt[6 + 243];
    unsigned char ev[512];
    while (off < size) {
        int seg = size - off; if (seg > 243) seg = 243;
        pkt[0] = 0x01; pkt[1] = 0x00; pkt[2] = 0xfc; pkt[3] = (unsigned char)(seg + 2);
        pkt[4] = 0x1e; pkt[5] = (unsigned char)seg;
        memcpy(pkt + 6, buf + off, (size_t)seg);
        if (uart_tx(pkt, seg + 6) < 0) { logmsg("%s: tx fail at off=%d", name, off); return -1; }
        int is_last = (off + seg >= size) || (seg < 243);
        if (wait_each || is_last) {
            int ml = (int)sizeof(ev);
            if (wait_ev(wait_each ? 5000 : 5000, 0xff, 4, -1, ev, &ml) < 0) {
                logmsg("%s: no response idx=%d off=%d", name, idx, off);
                return -1;
            }
            int result = (ml >= 6) ? ev[5] : -1;
            if (result != 0) { logmsg("%s: result=%d idx=%d", name, result, idx); return -1; }
            if (is_last) { logmsg("%s: last response result=%d idx=%d", name, result, idx); }
        } else if (dmode == 1 || dmode == 3) {
            usleep(g_cts ? 100 : 22000);
        } else {
            int ml = (int)sizeof(ev);
            if (wait_ev(4000, 0xff, 4, -1, ev, &ml) < 0) {
                logmsg("%s: no seg response idx=%d off=%d", name, idx, off); return -1;
            }
            if (ml >= 6 && ev[5] != 0) { logmsg("%s: seg result=%d idx=%d", name, ev[5], idx); return -1; }
        }
        off += seg; idx++;
        if (idx % 100 == 0) logmsg("%s: progress %d/%d (%d seg)", name, off, size, idx);
    }
    logmsg("%s: finished off=%d/%d segs=%d", name, off, size, idx);
    return 0;
}


/* ================= persistent HCI bridge (virtual transport backend) ================= */
#define BR_NSOCKS 3
static const char *g_sock_paths[BR_NSOCKS] = {
    "/private/var/local/bt/hci.sock",
    "/private/var/mobile/btvirt.sock",
    "/private/var/tmp/btvirt.sock",
};
static int listen_fds[BR_NSOCKS] = { -1, -1, -1 };
static int client_fd = -1;
static unsigned long st_tx_pkts = 0, st_tx_bytes = 0, st_rx_pkts = 0, st_rx_bytes = 0;

static void log_hexline(const char *tag, unsigned long idx, const unsigned char *p, int n)
{
    char line[420];
    int q = snprintf(line, sizeof(line), "%s[%lu] h4=%02x len=%d", tag, idx, p[0], n);
    int m = n < 48 ? n : 48;
    for (int i = 0; i < m && q < (int)sizeof(line) - 4; i++)
        q += snprintf(line + q, sizeof(line) - q, " %02x", p[i]);
    if (m < n) snprintf(line + q, sizeof(line) - q, " ...");
    logmsg("%s", line);
}

static unsigned char txlogbuf[8192];
static int txloglen = 0;

static void txlog_feed(const unsigned char *buf, int n)
{
    for (int i = 0; i < n; i++)
        if (txloglen < (int)sizeof(txlogbuf)) txlogbuf[txloglen++] = buf[i];
    while (txloglen > 0) {
        unsigned char t = txlogbuf[0];
        int need = -1;
        if (t == 0x01) { if (txloglen < 4) break; need = 4 + txlogbuf[3]; }
        else if (t == 0x02) { if (txloglen < 5) break; need = 5 + txlogbuf[3] + (txlogbuf[4] << 8); }
        else if (t == 0x03) { if (txloglen < 4) break; need = 4 + txlogbuf[3]; }
        else if (t == 0x05) { if (txloglen < 5) break; need = 5 + txlogbuf[3] + (txlogbuf[4] << 8); }
        else { memmove(txlogbuf, txlogbuf + 1, txloglen - 1); txloglen--; continue; }
        if (need <= 0 || need > 4096) { memmove(txlogbuf, txlogbuf + 1, txloglen - 1); txloglen--; continue; }
        if (txloglen < need) break;
        unsigned long idx = ++st_tx_pkts;
        st_tx_bytes += (unsigned long)need;
        if (idx <= 80) log_hexline("TX", idx, txlogbuf, need);
        memmove(txlogbuf, txlogbuf + need, txloglen - need);
        txloglen -= need;
        if (idx % 50 == 0) logmsg("TXSTAT tx_pkts=%lu rx_pkts=%lu", st_tx_pkts, st_rx_pkts);
    }
}

static int sock_write_all(int fd, const unsigned char *p, int n)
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

static void rx_remove(int n)
{
    if (n >= rxlen) { rxlen = 0; return; }
    memmove(rxbuf, rxbuf + n, (size_t)(rxlen - n) * 4);
    rxlen -= n;
}

/* HCI_IBS host TX power state: 0=ASLEEP, 1=WAKING (WAKE_IND sent, wait WAKE_ACK), 2=AWAKE */
static int ibs_tx_state = 0;
static int g_ibs_enabled = 0; /* run172: upstream raphael_bt_ibs=0 (NVM IBS off) */
static uint64_t ibs_last_tx_ms = 0;
static uint64_t ibs_wake_sent_ms = 0;
static uint64_t ibs_wait_log_ms = 0;
static unsigned char ibs_pending[4096];
static int ibs_pending_len = 0;
static unsigned long st_drop_noise = 0;

/* Flush queued host HCI bytes as soon as the controller acknowledges WAKE_IND.
   Run160 showed the old 450 ms fallback dropping commands that were sent while
   the controller was still waking: Read Local Version timed out and bluetoothd
   restarted three times before the link settled. */
static void ibs_wake_ack(void)
{
    if (ibs_tx_state != 1) return;
    ibs_tx_state = 2;
    logmsg("IBS: WAKE_ACK -> host AWAKE pending=%d", ibs_pending_len);
    if (ibs_pending_len > 0) {
        int r = uart_tx(ibs_pending, ibs_pending_len);
        if (r < 0) logmsg("IBS: pending uart_tx failed n=%d", ibs_pending_len);
        ibs_last_tx_ms = now_ms();
        ibs_pending_len = 0;
    }
}

static void bridge_pump_rx(void)
{
    rx_pump();
    for (;;) {
        if (rxlen <= 0) return;
        unsigned t = rxbuf[0] & 0xffU;
        if (!g_ibs_enabled && (t == 0xfd || t == 0xfc || t == 0xfe)) {
            rx_remove(1);
            continue;
        }
        if (t == 0xfd) {
            unsigned char ack = 0xfc;
            logmsg("IBS: WAKE_IND -> WAKE_ACK (live)");
            uart_tx(&ack, 1);
            if (ibs_tx_state != 2) {
                /* Controller is awake now: flush anything queued while we thought it slept. */
                ibs_tx_state = 2;
                if (ibs_pending_len > 0) {
                    int r = uart_tx(ibs_pending, ibs_pending_len);
                    if (r < 0) logmsg("IBS: pending uart_tx failed n=%d", ibs_pending_len);
                    ibs_last_tx_ms = now_ms();
                    ibs_pending_len = 0;
                }
            }
            rx_remove(1);
            continue;
        }
        if (t == 0xfc) {
            ibs_wake_ack();
            rx_remove(1);
            continue;
        }
        if (t == 0xfe) {
            /* run171: WCN3990 sends SLEEP_IND when idle.  run170 ignored it, kept host
               state AWAKE, and wrote the next HCI command into a sleeping UART; the
               command was lost/delayed ~10 s, bluetoothd timed out (reason 621/0xe12)
               and late CCs killed the next init.  Ack the sleep and require WAKE_IND
               before the next host TX. */
            unsigned char sack = 0xff;
            logmsg("IBS: SLEEP_IND -> SLEEP_ACK (state %d pending=%d)", ibs_tx_state, ibs_pending_len);
            uart_tx(&sack, 1);
            if (ibs_tx_state == 1) {
                unsigned char w = 0xfd;
                ibs_wake_sent_ms = now_ms();
                uart_tx(&w, 1);
            } else {
                ibs_tx_state = 0;
            }
            rx_remove(1);
            continue;
        }
        int need = -1;
        if (t == 0x04) { if (rxlen < 3) return; need = 3 + (int)(rxbuf[2] & 0xffU); }
        else if (t == 0x02) { if (rxlen < 5) return; need = 5 + (int)(rxbuf[3] & 0xffU) + ((int)(rxbuf[4] & 0xffU) << 8); }
        else if (t == 0x03) { if (rxlen < 4) return; need = 4 + (int)(rxbuf[3] & 0xffU); }
        else if (t == 0x05) { if (rxlen < 5) return; need = 5 + (int)(rxbuf[3] & 0xffU) + ((int)(rxbuf[4] & 0xffU) << 8); }
        else { rx_remove(1); continue; }
        if (need <= 0 || need > 4096) { rx_remove(1); continue; }
        if (rxlen < need) return;
        unsigned char pkt[4096];
        for (int i = 0; i < need; i++) pkt[i] = (unsigned char)(rxbuf[i] & 0xffU);
        unsigned long idx = ++st_rx_pkts;
        st_rx_bytes += (unsigned long)need;
        if (idx <= 80) log_hexline("RX", idx, pkt, need);
        /* WCN3990 firmware emits verbose debug/log frames on UART as ISO(0x05) and as
           ACL/SCO packets with invalid connection handles (e.g. 0x2edc).  Forwarding
           them into the iOS HCI stack only injects bogus events and wastes cycles. */
        int noise = 0;
        if (t == 0x05) noise = 1;
        else if (t == 0x02) {
            unsigned h = (unsigned)(pkt[1] & 0xffU) | ((unsigned)(pkt[2] & 0x0fU) << 8);
            if (h > 0x0effU) noise = 1;
        } else if (t == 0x03) {
            unsigned h = (unsigned)(pkt[1] & 0xffU) | ((unsigned)(pkt[2] & 0x0fU) << 8);
            if (h > 0x0effU || need <= 4) noise = 1;
        }
        if (noise) {
            st_drop_noise++;
            if (st_drop_noise <= 5) logmsg("RX drop debug frame t=%02x len=%d", t, need);
        } else if (client_fd >= 0) {
            if (sock_write_all(client_fd, pkt, need) < 0) {
                logmsg("BRIDGE: client send failed: %s", strerror(errno));
                close(client_fd);
                client_fd = -1;
            }
        }
        rx_remove(need);
        if (idx % 50 == 0) logmsg("RXSTAT rx_pkts=%lu tx_pkts=%lu", st_rx_pkts, st_tx_pkts);
    }
}

/* Host side HCI_IBS wake before UART TX.  WCN3990 sleeps its UART when idle; a raw
   write while asleep is lost/delayed until the controller wakes itself, which made
   bluetoothd HCI commands time out and late duplicates kill the next init. */
static int ibs_host_tx(const unsigned char *buf, int len)
{
    if (len <= 0) return 0;
    if (!g_ibs_enabled) return uart_tx(buf, len);
    if (len > (int)sizeof(ibs_pending) - ibs_pending_len) {
        if (!ibs_pending_len) return uart_tx(buf, len);
        len = (int)sizeof(ibs_pending) - ibs_pending_len;
    }
    memcpy(ibs_pending + ibs_pending_len, buf, (size_t)len);
    ibs_pending_len += len;
    if (ibs_tx_state == 2) {
        int r = uart_tx(ibs_pending, ibs_pending_len);
        ibs_last_tx_ms = now_ms();
        ibs_pending_len = 0;
        return r;
    }
    if (ibs_tx_state != 1) {
        unsigned char w = 0xfd;
        ibs_tx_state = 1;
        ibs_wake_sent_ms = now_ms();
        ibs_wait_log_ms = ibs_wake_sent_ms;
        uart_tx(&w, 1);
        logmsg("IBS: host WAKE_IND sent pending=%d", ibs_pending_len);
    }
    return 0;
}

/* Retry WAKE_IND while WAKING; never flush queued bytes until WAKE_ACK. */
static void ibs_tick(void)
{
    if (ibs_tx_state != 1) return;
    uint64_t now = now_ms();
    if (now - ibs_wake_sent_ms >= 100) {
        unsigned char w = 0xfd;
        ibs_wake_sent_ms = now;
        uart_tx(&w, 1);
        if (now - ibs_wait_log_ms >= 1000) {
            ibs_wait_log_ms = now;
            logmsg("IBS: waiting WAKE_ACK pending=%d", ibs_pending_len);
        }
    }
}

static void bridge_setup_sockets(void)
{
    mkdir("/private/var/local/bt", 0777);
    for (int i = 0; i < BR_NSOCKS; i++) {
        const char *path = g_sock_paths[i];
        unlink(path);
        int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0) continue;
        struct sockaddr_un addr;
        memset(&addr, 0, sizeof(addr));
        addr.sun_family = AF_UNIX;
        strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);
        if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
            logmsg("BRIDGE: bind %s failed: %s", path, strerror(errno));
            close(fd);
            continue;
        }
        chmod(path, 0666);
        if (listen(fd, 2) < 0) {
            logmsg("BRIDGE: listen %s failed: %s", path, strerror(errno));
            close(fd);
            unlink(path);
            continue;
        }
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
        listen_fds[i] = fd;
        logmsg("BRIDGE: listening %s", path);
    }
}

static void bridge_run(void)
{
    signal(SIGPIPE, SIG_IGN);
    bridge_setup_sockets();
    logmsg("BRIDGE: ready");
    uint64_t tlast = now_ms();
    for (;;) {
        if (client_fd < 0) {
            for (int i = 0; i < BR_NSOCKS; i++) {
                if (listen_fds[i] < 0) continue;
                int c = accept(listen_fds[i], NULL, NULL);
                if (c >= 0) {
                    client_fd = c;
                    fcntl(c, F_SETFL, fcntl(c, F_GETFL, 0) | O_NONBLOCK);
                    logmsg("BRIDGE: client connected via %s", g_sock_paths[i]);
                    break;
                }
            }
        }
        bridge_pump_rx();
        ibs_tick();
        if (client_fd >= 0) {
            unsigned char cbuf[2048];
            int n = (int)read(client_fd, cbuf, sizeof(cbuf));
            if (n > 0) {
                txlog_feed(cbuf, n);
                if (ibs_host_tx(cbuf, n) < 0) logmsg("BRIDGE: uart_tx failed n=%d", n);
            } else if (n == 0) {
                logmsg("BRIDGE: client EOF");
                close(client_fd);
                client_fd = -1;
                ibs_pending_len = 0; /* drop stale commands from dead bluetoothd */
            } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                logmsg("BRIDGE: client read error: %s", strerror(errno));
                close(client_fd);
                client_fd = -1;
                ibs_pending_len = 0;
            }
        }
        uint64_t now = now_ms();
        /* run162: never send host SLEEP_IND. Run161 showed that sleeping right after
           the last init command (0xfe2c) loses its CC; bluetoothd waits 15 s then
           reports fatal 0xe12 BD_VSC_MATCHTABLE_CONFIG. Keep the host AWAKE forever
           and still reply WAKE_ACK to controller WAKE_IND. */
        if (0 && ibs_tx_state == 2 && ibs_pending_len == 0 && now - ibs_last_tx_ms >= 2000) {
            unsigned char slp = 0xfe;
            ibs_tx_state = 0;
            uart_tx(&slp, 1);
            logmsg("IBS: host SLEEP_IND");
        }
        if (now - tlast >= 5000) {
            tlast = now;
            if (st_tx_pkts || st_rx_pkts)
                logmsg("STATS tx_pkts=%lu tx_bytes=%lu rx_pkts=%lu rx_bytes=%lu client=%d drop=%lu",
                       st_tx_pkts, st_tx_bytes, st_rx_pkts, st_rx_bytes, client_fd, st_drop_noise);
        }
        usleep(150);
    }
}

/* ---- raphael baseband/NVM helpers ---- */
/* Stock adapter address from Android /data/misc/bluedroid/bt_config.conf (20:f4:78:01:4b:24).
   Can be overridden by /private/var/local/bt/bdaddr (one text MAC per line). */
#define RAPHAEL_BT_MAC_DEFAULT "20:f4:78:01:4b:24"

static int parse_mac6(const char *s, unsigned char out[6])
{
    unsigned int b[6];
    if (!s) return -1;
    if (sscanf(s, "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != 6)
        return -1;
    for (int i = 0; i < 6; i++) {
        if (b[i] > 0xff) return -1;
        out[i] = (unsigned char)b[i];
    }
    return 0;
}

static int load_bt_mac(unsigned char out[6])
{
    static const char *paths[] = {
        "/private/var/local/bt/bdaddr",
        "/var/local/bt/bdaddr",
    };
    char line[128];
    if (parse_mac6(RAPHAEL_BT_MAC_DEFAULT, out) < 0) return -1;
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        FILE *f = fopen(paths[i], "r");
        if (!f) continue;
        if (fgets(line, sizeof(line), f) && parse_mac6(line, out) == 0) {
            fclose(f);
            logmsg("BD_ADDR source %s -> %02x:%02x:%02x:%02x:%02x:%02x",
                   paths[i], out[0], out[1], out[2], out[3], out[4], out[5]);
            return 0;
        }
        fclose(f);
    }
    logmsg("BD_ADDR default -> %02x:%02x:%02x:%02x:%02x:%02x",
           out[0], out[1], out[2], out[3], out[4], out[5]);
    return 0;
}

/* EDL_GET_BID_REQ_CMD (0x23) via EDL_PATCH_CMD_OPCODE 0xfc00.  WCN3990 can answer
   either as vendor event 0xff or as command-complete 0x0e; accept both. */
static int qca_read_board_id(void)
{
    unsigned char cmd[5] = { 0x01, 0x00, 0xfc, 0x01, 0x23 };
    unsigned char ev[64];
    if (uart_tx(cmd, 5) < 0) return -1;
    uint64_t t0 = now_ms();
    while ((int)(now_ms() - t0) < 1500) {
        int ml = (int)sizeof(ev);
        if (wait_ev(300, -1, -1, -1, ev, &ml) < 0)
            continue;
        if (ml < 6) continue;
        int evt = ev[1] & 0xff;
        if (evt == 0x0e && ml >= 11) {
            int op = (ev[4] & 0xff) | ((ev[5] & 0xff) << 8);
            if (op == 0xfc00 && (ev[6] & 0xff) == 0 && (ev[7] & 0xff) == 0x23) {
                int bid = ((ev[9] & 0xff) << 8) | (ev[10] & 0xff);
                logmsg("BOARD_ID(cmd_complete) bid=0x%04x", bid);
                return bid;
            }
        } else if (evt == 0xff && ml >= 8) {
            if ((ev[3] & 0xff) == 0 && (ev[4] & 0xff) == 0x23) {
                int bid = ((ev[6] & 0xff) << 8) | (ev[7] & 0xff);
                logmsg("BOARD_ID(vendor_evt) bid=0x%04x", bid);
                return bid;
            }
        }
    }
    logmsg("BOARD_ID: no response, using generic crnv21.bin");
    return -1;
}

static unsigned char *load_nvm_file(int board_id, int *nsize)
{
    char path[160];
    unsigned char *buf = NULL;
    if (board_id >= 0 && board_id <= 0xff) {
        unsigned int b = (unsigned int)board_id;
        snprintf(path, sizeof(path), "/private/var/local/bt/crnv21.b%02x", b);
        buf = load_file(path, nsize);
        if (!buf) {
            snprintf(path, sizeof(path), "/var/local/bt/crnv21.b%02x", b);
            buf = load_file(path, nsize);
        }
        if (buf) {
            logmsg("NVM board file crnv21.b%02x (%d bytes)", b, *nsize);
            return buf;
        }
        logmsg("NVM board file crnv21.b%02x not present, fallback crnv21.bin", b);
    }
    buf = load_file("/private/var/local/bt/crnv21.bin", nsize);
    if (!buf) buf = load_file("/var/local/bt/crnv21.bin", nsize);
    if (buf) logmsg("NVM generic file crnv21.bin (%d bytes)", *nsize);
    return buf;
}

int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    pm_fd = open("/dev/pmem", O_RDWR);
    log_fd = open("/private/var/local/btbridge.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (log_fd < 0) log_fd = open("/var/local/btbridge.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
    logmsg("btpmem: start pid=%d pm_fd=%d", getpid(), pm_fd);
    if (pm_fd < 0) { logmsg("open /dev/pmem failed: %s", strerror(errno)); return 1; }

    dump_state("cold");
    logmsg("stage: power on");
    bt_power_on();
    logmsg("stage: pinmux");
    bt_pinmux();
    logmsg("stage: gcc enable");
    gcc_enable();
    usleep(10000);
    dump_state("after-clk");
    logmsg("stage: geni setup");
    geni_setup();
    dump_state("after-geni-setup");
    logmsg("stage: power-on pulse");

    /* power-on pulse sequence exactly as bt_probe6 under TWRP */
    set_rts(0);
    set_baud(115200, 0); set_rts(0); drain_rx(20, "flush-init");
    set_baud(2400, 0); usleep(50000);
    logmsg("== write C0 at 2400 ==");
    unsigned char c0 = 0xC0;
    uart_tx(&c0, 1);
    set_rts(1); usleep(30000); show_cts("afterC0");
    set_rts(0); set_baud(115200, 0); drain_rx(20, "flush-preFC");
    logmsg("== write FC at 115200 ==");
    unsigned char fc = 0xFC;
    uart_tx(&fc, 1);
    set_rts(1); usleep(150000); show_cts("afterFC");
    drain_rx(150, "drain");

    logmsg("== enable CRTSCTS ==");
    set_baud(115200, 1); set_rts(1); usleep(50000); show_cts("cts");

    /* 1. HCI version query at 115200 */
    logmsg("== HCI version query (115200) ==");
    unsigned char vcmd[5] = { 1, 0x00, 0xfc, 1, 0x19 };
    uart_tx(vcmd, 5);
    unsigned char ev[512]; int evlen = sizeof(ev);
    if (wait_ev(2000, 0xff, 2, -1, ev, &evlen) < 0) { logmsg("NO VERSION RESPONSE"); return 2; }
    if (evlen >= 17) {
        uint32_t prod = ev[5] | (ev[6] << 8) | (ev[7] << 16) | ((uint32_t)ev[8] << 24);
        uint16_t patch = (uint16_t)(ev[9] | (ev[10] << 8));
        uint16_t rom = (uint16_t)(ev[11] | (ev[12] << 8));
        logmsg("VER product_id=0x%08x patch_ver=0x%04x rom_ver=0x%04x", prod, patch, rom);
    }

    /* switch controller+host to 3M */
    logmsg("== switch to 3M ==");
    set_baud(115200, 0); set_rts(0); usleep(10000); show_cts("pre-spd");
    unsigned char spd[5] = { 1, 0x48, 0xfc, 1, 0x0e };
    uart_tx(spd, 5);
    usleep(20000);
    set_baud(3000000, 0); set_rts(1); set_baud(3000000, 1); set_rts(1);
    usleep(150000); drain_rx(120, "at3M"); show_cts("3M");
    logmsg("== HCI version query at 3M ==");
    uart_tx(vcmd, 5);
    evlen = sizeof(ev);
    if (wait_ev(2000, 0xff, 2, -1, ev, &evlen) == 0 && evlen >= 17) {
        logmsg("VER3M product_id=0x%08x patch=0x%04x rom=0x%04x",
               ev[5] | (ev[6] << 8) | (ev[7] << 16) | ((uint32_t)ev[8] << 24),
               ev[9] | (ev[10] << 8), ev[11] | (ev[12] << 8));
    } else logmsg("NO 3M VERSION RESPONSE");

    /* 2. patch download */
    int psize = 0;
    unsigned char *patchbuf = load_file("/private/var/local/bt/crbtfw21.tlv", &psize);
    if (!patchbuf) patchbuf = load_file("/var/local/bt/crbtfw21.tlv", &psize);
    if (!patchbuf) { logmsg("no patch file"); return 3; }
    int dmode = 0; unsigned prod = 0, rom = 0;
    if (psize >= 28) {
        uint32_t total = patchbuf[4] | (patchbuf[5] << 8) | (patchbuf[6] << 16) | ((uint32_t)patchbuf[7] << 24);
        uint32_t dlen = patchbuf[8] | (patchbuf[9] << 8) | (patchbuf[10] << 16) | ((uint32_t)patchbuf[11] << 24);
        dmode = patchbuf[14];
        prod = (unsigned)(patchbuf[16] | (patchbuf[17] << 8));
        rom = (unsigned)(patchbuf[18] | (patchbuf[19] << 8));
        logmsg("PATCH size=%d total=%u dlen=%u dmode=%d prod=0x%04x rom=0x%04x", psize, total, dlen, dmode, prod, rom);
    }
    if (vendor_tlv_download("PATCH", patchbuf, psize, dmode, 0) < 0) { logmsg("PATCH failed"); return 5; }

    /* 2b. board id (WCN3990 answers 0x23; used to pick crnv21.bXX) */
    int board_id = qca_read_board_id();

    /* 3. NVM download */
    usleep(20000);
    int nsize = 0;
    unsigned char *nvmbuf = load_nvm_file(board_id, &nsize);
    if (!nvmbuf) { logmsg("no nvm file"); return 6; }
    unsigned char bt_mac[6];
    if (load_bt_mac(bt_mac) < 0) return 8;
    unsigned char bt_mac_le[6];
    for (int i = 0; i < 6; i++) bt_mac_le[i] = bt_mac[5 - i];
    int patched_hci = 0, patched_ds = 0, patched_bd = 0, nt = 0;
    size_t noff = 8;
    while (noff + 12 <= (size_t)nsize) {
        uint16_t id = (uint16_t)(nvmbuf[noff] | (nvmbuf[noff + 1] << 8));
        uint16_t tlen = (uint16_t)(nvmbuf[noff + 2] | (nvmbuf[noff + 3] << 8));
        if (noff + 12 + tlen > (size_t)nsize) break;
        if (id == 2 && tlen == 6) {
            unsigned char *d = nvmbuf + noff + 12;
            logmsg("NVM tag BD_ADDR old=%02x %02x %02x %02x %02x %02x", d[0], d[1], d[2], d[3], d[4], d[5]);
            memcpy(d, bt_mac_le, 6);
            patched_bd++;
            logmsg("NVM tag BD_ADDR new=%02x %02x %02x %02x %02x %02x", d[0], d[1], d[2], d[3], d[4], d[5]);
        } else if (id == 17 && tlen >= 3) {
            unsigned char *d = nvmbuf + noff + 12;
            logmsg("NVM tag HCI at %zu old=%02x %02x %02x", noff, d[0], d[1], d[2]);
            d[0] &= (unsigned char)~0x80; d[2] = 0x0e; patched_hci++;
            logmsg("NVM tag HCI new=%02x %02x %02x", d[0], d[1], d[2]);
        } else if (id == 27 && tlen >= 1) {
            nvmbuf[noff + 12] &= (unsigned char)~0x01; patched_ds++;
        }
        nt++; noff += 12 + tlen;
    }
    logmsg("NVM size=%d tags=%d end=%zu hci=%d ds=%d bd=%d IBS=off deep=off (raphael_bt_ibs=0 upstream default)", nsize, nt, noff, patched_hci, patched_ds, patched_bd);
    if (!patched_hci) logmsg("WARN: HCI tag not found in NVM");
    if (!patched_bd) logmsg("WARN: BD_ADDR tag not found in NVM");
    if (vendor_tlv_download("NVM", nvmbuf, nsize, 0, 1) < 0) { logmsg("NVM failed"); return 7; }

    /* 4. HCI Reset at 3M */
    usleep(20000);
    logmsg("== HCI Reset at 3000000 ==");
    unsigned char reset[4] = { 0x01, 0x03, 0x0c, 0x00 };
    uart_tx(reset, 4);
    evlen = sizeof(ev);
    if (wait_ev(3000, 0x0e, -1, 0x0c03, ev, &evlen) == 0) {
        logmsg("HCI Reset CC status=%d", evlen >= 7 ? ev[6] : -1);
    } else {
        logmsg("No HCI Reset CC at 3M; try version query");
        uart_tx(vcmd, 5);
        evlen = sizeof(ev);
        logmsg("post-reset version query %s", wait_ev(1500, 0xff, 2, -1, ev, &evlen) == 0 ? "OK" : "no response");
    }

    /* 5. identity queries */
    unsigned char q[4] = { 0x01, 0x01, 0x10, 0x00 };
    logmsg("== HCI Read Local Version ==");
    uart_tx(q, 4); evlen = sizeof(ev);
    if (wait_ev(2000, 0x0e, -1, 0x1001, ev, &evlen) == 0) {
        logmsg("LOCAL_VER len=%d status=%d hci_ver=%d hci_rev=0x%04x lmp_ver=%d mfg=0x%04x lmp_sub=0x%04x",
               evlen, evlen > 6 ? ev[6] : -1, evlen > 7 ? ev[7] : -1,
               evlen > 9 ? (ev[8] | (ev[9] << 8)) : 0, evlen > 10 ? ev[10] : -1,
               evlen > 12 ? (ev[11] | (ev[12] << 8)) : 0, evlen > 14 ? (ev[13] | (ev[14] << 8)) : 0);
    } else logmsg("NO LOCAL VERSION CC");
    q[1] = 0x09; q[2] = 0x10;
    logmsg("== HCI Read BD_ADDR ==");
    uart_tx(q, 4); evlen = sizeof(ev);
    if (wait_ev(2000, 0x0e, -1, 0x1009, ev, &evlen) == 0 && evlen >= 13) {
        logmsg("BD_ADDR status=%d mac=%02x:%02x:%02x:%02x:%02x:%02x", ev[6],
               ev[12], ev[11], ev[10], ev[9], ev[8], ev[7]);
    } else logmsg("NO BD_ADDR CC");
    q[1] = 0x03; q[2] = 0x10;
    logmsg("== HCI Read Local Features ==");
    uart_tx(q, 4); evlen = sizeof(ev);
    if (wait_ev(2000, 0x0e, -1, 0x1003, ev, &evlen) == 0) {
        char f[64]; int p = 0;
        for (int i = 7; i < evlen && i < 15; i++) p += snprintf(f + p, sizeof(f) - p, "%02x", ev[i]);
        logmsg("FEATURES len=%d status=%d feat=%s", evlen, evlen > 6 ? ev[6] : -1, f);
    } else logmsg("NO FEATURES CC");

    logmsg("ALL DONE");
    dump_state("final");
    logmsg("BRIDGE: init complete, entering server loop");
    fsync(log_fd);
    ibs_tx_state = 2;
    bridge_run();
    return 0;
}

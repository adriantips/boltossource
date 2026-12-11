#include <stdint.h>
#include "mini.h"
#include "sdio.h"
#include "wlan.h"
#include "wpa.h"
#include "kprintf.h"
#include "string.h"
#include "stdio.h"

// The 4 Pro's AIC8800D80: Wi-Fi 6 and Bluetooth on one chip, Wi-Fi over SDIO.
// Its ROM takes "debug" messages that poke memory, so the Bluetooth patch and the Wi-Fi
// firmware go in that way: a few thousand round trips, run a slice at a time from
// wifi_poll so the screen keeps moving. Then the firmware is a FullMAC that scans, joins
// and holds the keys, and Mini only does the WPA2 handshake.

extern const uint8_t _binary_fmacfw_8800d80_u02_bin_start[], _binary_fmacfw_8800d80_u02_bin_end[];
extern const uint8_t _binary_fmacfw_8800d80_h_u02_bin_start[], _binary_fmacfw_8800d80_h_u02_bin_end[];
extern const uint8_t _binary_fw_adid_8800d80_u02_bin_start[], _binary_fw_adid_8800d80_u02_bin_end[];
extern const uint8_t _binary_fw_patch_8800d80_u02_bin_start[], _binary_fw_patch_8800d80_u02_bin_end[];
extern const uint8_t _binary_fw_patch_table_8800d80_u02_bin_start[], _binary_fw_patch_table_8800d80_u02_bin_end[];

// function 1's registers
#define R_INTR_EN    0x00
#define R_INTR_PEND  0x01
#define R_FLOW       0x03
#define R_STATUS     0x04
#define R_BYTELEN    0x05
#define R_BYTEMODE   0x07
#define R_RD_FIFO    0x0F
#define R_WR_FIFO    0x10
#define BLK          512
#define CHIPBUF      1536

// messages: the task is the id's top bits
#define MM_RESET            0x0000
#define MM_START            0x0002
#define MM_VERSION          0x0004
#define MM_ADD_IF           0x0006
#define MM_KEY_ADD          0x0024
#define MM_SET_RF_CALIB     0x0069
#define MM_GET_MAC_ADDR     0x0073
#define MM_SET_STACK_START  0x007b
#define MM_GET_FW_VERSION   0x0080
#define DBG_MEM_READ        0x0400
#define DBG_MEM_WRITE       0x0402
#define DBG_BLOCK_WRITE     0x040b
#define DBG_START_APP       0x040d
#define SCANU_START         0x1000
#define SCANU_DONE          0x1001
#define SCANU_RESULT        0x1004
#define SCANU_STARTED       0x1009
#define ME_CONFIG           0x1400
#define ME_CHAN_CONFIG      0x1402
#define ME_SET_CONTROL_PORT 0x1404
#define SM_CONNECT          0x1800
#define SM_CONNECT_IND      0x1802
#define SM_DISCONNECT       0x1803
#define SM_DISCONNECT_IND   0x1805
#define DRV_TASK            100

#define CIPHER_TKIP  1
#define CIPHER_CCMP  2
#define PORT_HOST    (1u << 0)
#define WPA_IN_USE   (1u << 3)

#define FW_ADDR      0x00120000u

enum { B_IDLE, B_POWER, B_PROBE, B_ADID, B_PATCH, B_TABLE, B_WIFI, B_PATCHCFG, B_START, B_BOOT, B_LMAC, B_DONE, B_FAILED };

static netif_t wlan;
static struct {
    int state, stage, busy, in_rx;
    char why[120];
    uint8_t mac[6], vif, sta, five;
    uint32_t rev, subrev, chip_h;
    const uint8_t *fw; uint32_t fwlen;
    uint32_t addr_adid, addr_patch;
    uint32_t off, entry, pair;     // where the slicer is
    uint64_t t, t0;
    volatile int got;
    uint16_t wait_id;
    uint8_t cfm[96];
    int cfm_len;
    wifi_net_t nets[WIFI_MAXNETS];
    int nnets, scanning;
    uint64_t scan_end;
    char ssid[33];
    wifi_net_t bss;
    uint8_t pmk[32];
    int8_t rssi;
    uint64_t deadline, keys_at;
    int want_up, hs, hs_fail, keys_due;
    uint8_t anonce[32], snonce[32], ptk[48], replay[8], rsn_ie[24];
    int rsn_len;
    uint8_t gtk[32], gtk_rsc[8];
    int gtk_len, gtk_id;
    uint32_t msgs, rx_frames, tx_frames, tx_full, rx_err, eapol;
    int quiet, bt_in;                  // loading for Bluetooth alone; its patch is in
} A;

static inline void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static inline void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }
static inline uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static inline uint32_t get32(const uint8_t *p) { return get16(p) | (uint32_t)get16(p + 2) << 16; }

static void say(int state, const char *why) {
    A.state = state;
    snprintf(A.why, sizeof A.why, "%s", why);
    kprintf("[wifi] %s\n", why);
    shell_request_frame();
}

static int fail(const char *why) {
    A.stage = B_FAILED;
    say(A.quiet ? WIFI_OFF : WIFI_FAILED, why);
    return -1;
}

// The header's CRC: x^8 + x^2 + x + 1, top bit first
static uint8_t crc8(const uint8_t *p, int n) {
    uint8_t c = 0;
    while (n--) {
        for (uint8_t i = 0x80; i; i >>= 1) {
            c = (c & 0x80) ? (uint8_t)((c << 1) ^ 7) : (uint8_t)(c << 1);
            if (*p & i) c ^= 7;
        }
        p++;
    }
    return c;
}

// The chip says how many 1536-byte buffers it has free; data keeps two spare for messages
static int room(uint32_t bytes, int spare) {
    for (int tries = 0; tries < 100; tries++) {
        int e = 0;
        uint8_t fc = sdio_readb(1, R_FLOW, &e);
        if (e) return -1;
        if (fc > spare && bytes < (uint32_t)fc * CHIPBUF) return 0;
        delay_us(tries < 30 ? 200 : 2000);
    }
    return -1;
}

// Short frames get a 4-byte tail and go out as whole blocks, as the vendor's do
static uint32_t pad_out(uint8_t *b, uint32_t n) {
    uint32_t m = (n + 3) & ~3u;
    memset(b + n, 0, m - n);
    if (m % BLK) { memset(b + m, 0, BLK + 4); m = (m + 4 + BLK - 1) / BLK * BLK; }
    return m;
}

static uint8_t txb[2048 + BLK] __attribute__((aligned(64)));

static int send_msg(uint16_t id, const void *param, int plen) {
    uint32_t len = 8 + (uint32_t)plen;
    if (len + 8 + 4 + BLK > 2048) return -1;
    uint8_t *b = txb;
    put16(b, len + 4);
    b[1] &= 0x0F;
    b[2] = 0x11;
    b[3] = crc8(b, 3);
    put32(b + 4, 0);
    put16(b + 8, id); put16(b + 10, id >> 10); put16(b + 12, DRV_TASK); put16(b + 14, (uint32_t)plen);
    if (plen) memcpy(b + 16, param, (size_t)plen);
    uint32_t n = pad_out(b, len + 8);
    if (room(n, 0)) { A.tx_full++; return -1; }
    return sdio_rw(1, 1, R_WR_FIFO, 0, b, n);
}

static void msg_in(const uint8_t *m, uint32_t len);
static void data_in(const uint8_t *p, uint32_t len);

static uint8_t rxb[64 * 1024] __attribute__((aligned(64)));

static void parse(const uint8_t *b, uint32_t n) {
    uint32_t o = 0;
    while (o + 4 <= n) {
        uint32_t plen = get16(b + o);
        if (!plen) break;
        uint8_t type = b[o + 2];
        if ((type & 0x10) == 0x10) {
            if ((type & 0x7F) == 0x11 && o + 4 + plen <= n) msg_in(b + o + 4, plen);
            o += ((plen + 3) & ~3u) + 4;
        } else {
            if (o + 60 + plen <= n) data_in(b + o, plen);
            o += (plen + 60 + 3) & ~3u;
        }
    }
}

// One look at the chip: anything waiting gets read and handed out. 1 if there was.
static int rx_once(void) {
    if (A.in_rx) return 0;
    int e = 0;
    uint8_t st = sdio_readb(1, R_STATUS, &e);
    if (e || !st) return 0;
    if (st & 0x80) {
        uint8_t p = sdio_readb(1, R_INTR_PEND, &e);
        sdio_writeb(1, R_INTR_PEND, (uint8_t)(p & ~1));
    }
    uint32_t len, m = st | 8u;
    if (m > 120) len = m == 127 ? sdio_readb(1, R_BYTELEN, &e) * 4u : (st & 7u) * BLK;
    else len = st == 120 ? sdio_readb(1, R_BYTELEN, &e) * 4u : (st & 0x7Fu) * BLK;
    if (!len || len > sizeof rxb) return 0;
    A.in_rx = 1;
    if (sdio_rw(0, 1, R_RD_FIFO, 0, rxb, len)) A.rx_err++;
    else parse(rxb, len);
    A.in_rx = 0;
    return 1;
}

static int msg(uint16_t id, const void *p, int plen, uint16_t cfm, void *out, int cap, int ms) {
    A.wait_id = cfm; A.got = 0; A.cfm_len = 0;
    if (send_msg(id, p, plen)) { A.wait_id = 0; kprintf("[aic] message %04x didn't go out\n", id); return -1; }
    if (!cfm) return 0;
    uint64_t end = now_ms() + (uint64_t)ms, pump = now_ms() + 5;
    while (!A.got && now_ms() < end) {
        if (!rx_once()) delay_us(30);
        if (now_ms() > pump) { mini_pump(); pump = now_ms() + 5; }
    }
    A.wait_id = 0;
    if (!A.got) { kprintf("[aic] message %04x: no answer\n", id); return -1; }
    if (out) memcpy(out, A.cfm, (size_t)(cap < A.cfm_len ? cap : A.cfm_len));
    return 0;
}

static int dbg_wr(uint32_t addr, uint32_t v) {
    uint8_t p[8];
    put32(p, addr); put32(p + 4, v);
    return msg(DBG_MEM_WRITE, p, 8, DBG_MEM_WRITE + 1, 0, 0, 300);
}

static int dbg_rd(uint32_t addr, uint32_t *v) {
    uint8_t p[4], o[8];
    put32(p, addr);
    if (msg(DBG_MEM_READ, p, 4, DBG_MEM_READ + 1, o, 8, 300)) return -1;
    *v = get32(o + 4);
    return 0;
}

// The block message always carries 1 KiB; the size field says how much of it counts
static int dbg_block(uint32_t addr, const uint8_t *d, uint32_t n) {
    static uint8_t p[8 + 1024];
    put32(p, addr); put32(p + 4, n);
    memset(p + 8, 0, 1024);
    memcpy(p + 8, d, n);
    return msg(DBG_BLOCK_WRITE, p, sizeof p, DBG_BLOCK_WRITE + 1, 0, 0, 500);
}

// one 1 KiB step of an upload: 1 when it's all in
static int upload_step(uint32_t addr, const uint8_t *d, uint32_t len) {
    uint32_t n = len - A.off > 1024 ? 1024 : len - A.off;
    if (dbg_block(addr + A.off, d + A.off, n)) return -1;
    A.off += n;
    if (A.off < len) return 0;
    A.off = 0;
    return 1;
}

// The Bluetooth patch table: "AICBT_PT_TAG", then {name[16], type, pairs, pairs * {addr, value}}

#define TABLE     _binary_fw_patch_table_8800d80_u02_bin_start
#define TABLE_END _binary_fw_patch_table_8800d80_u02_bin_end

static const uint8_t *entry_at(uint32_t i, uint32_t *type, uint32_t *pairs) {
    const uint8_t *p = TABLE + 16;
    for (;;) {
        if (p + 24 > TABLE_END) return 0;
        uint32_t t = get32(p + 16), n = get32(p + 20);
        if (p + 24 + n * 8 > TABLE_END) return 0;
        if (!i--) { *type = t; *pairs = n; return p + 24; }
        p += 24 + n * 8;
    }
}

// The mode table's values, by position: say no hardware info, Bluetooth and Wi-Fi share
// the antenna, the host is on the UART at 1.5 Mbaud with flow control, no sleeping
// (that would need the wake pin dance), the default power.
static const uint32_t bt_mode[9] = { 1, 0xFFFFFFFFu, 0, 5, 2, 1500000, 1, 0, 0x6F2F };

static int table_step(void) {
    uint32_t type, pairs;
    const uint8_t *d = entry_at(A.entry, &type, &pairs);
    if (!d) return 1;
    if (type == 6 || A.pair >= pairs) { A.entry++; A.pair = 0; return 0; }   // 6 is a version string
    uint32_t v = get32(d + A.pair * 8 + 4);
    if (type == 3 && A.pair < 9) v = bt_mode[A.pair];
    if (dbg_wr(get32(d + A.pair * 8), v)) return -1;
    if (++A.pair == pairs && type == 4) delay_us(500);   // after the power-on writes
    return 0;
}

// The slicer

static int sdio_setup(void) {
    if (sdio_init()) return fail("The Wi-Fi chip didn't answer on its SDIO bus");
    int e = sdio_set_blksz(1, BLK);
    if (!e) e = sdio_enable_fn(1);
    if (!e) e = sdio_writeb(0, 0xF2, 0x7F);
    if (!e) e = sdio_writeb(0, 0xF1, 0x80);
    delay_ms(1);
    if (!e) e = sdio_writeb(1, R_BYTEMODE, 1);     // 1: no byte mode
    if (!e) e = sdio_writeb(0, 0x04, 0x07);
    if (!e) e = sdio_writeb(1, R_INTR_EN, 0x07);
    if (e) return fail("The Wi-Fi chip wouldn't take its SDIO settings");
    return 0;
}

static int probe(void) {
    uint32_t d = 0, s = 0;
    if (dbg_wr(0x40500058, 0x40)) return fail("The Wi-Fi chip's ROM didn't answer");
    sdio_writeb(0, 0xF1, 0);
    delay_ms(1);
    if (dbg_rd(0x40500000, &d) || dbg_rd(0x00000004, &s)) return fail("The Wi-Fi chip's ROM didn't answer");
    A.rev = (d >> 16) & 0x3F;
    A.chip_h = ((d >> 16) & 0xC0) == 0xC0;
    A.subrev = s >> 4;
    kprintf("[aic] AIC8800D80 rev %x subrev %x%s\n", (unsigned)A.rev, (unsigned)A.subrev, A.chip_h ? " (H)" : "");
    if (A.chip_h) { A.fw = _binary_fmacfw_8800d80_h_u02_bin_start; A.fwlen = (uint32_t)(_binary_fmacfw_8800d80_h_u02_bin_end - A.fw); }
    else if (A.rev == 3 || A.rev == 7) { A.fw = _binary_fmacfw_8800d80_u02_bin_start; A.fwlen = (uint32_t)(_binary_fmacfw_8800d80_u02_bin_end - A.fw); }
    else return fail("This revision of the Wi-Fi chip needs firmware Mini doesn't carry");
    if (A.fwlen < 65536 || TABLE_END - TABLE < 64 || memcmp(TABLE, "AICBT_PT_TAG", 12))
        return fail("This kernel was built without the Wi-Fi firmware");
    // the info table says where the patch goes; these are the U02 defaults
    A.addr_adid = 0x00201940; A.addr_patch = 0x0020b43c;
    uint32_t type, pairs;
    const uint8_t *inf = entry_at(0, &type, &pairs);
    if (inf && type == 0 && pairs >= 2) { A.addr_adid = get32(inf + 4); A.addr_patch = get32(inf + 12); }
    return 0;
}

// The firmware looks for a patch list at a spot it names; an empty one is fine
static int patch_config(void) {
    uint32_t cfg = 0, str = 0, ver = 0, start = 0x0016F800;
    if (dbg_rd(FW_ADDR + 0x198, &cfg) || dbg_rd(FW_ADDR + 0x1A0, &str) || dbg_rd(FW_ADDR + 0x1C, &ver)) return -1;
    if (ver > 0x06090100 && dbg_rd(FW_ADDR + 0x1A4, &start)) return -1;
    kprintf("[aic] Wi-Fi firmware %08x in, config at %x\n", (unsigned)ver, (unsigned)cfg);
    int e = dbg_wr(str + 0, 0x48435450) | dbg_wr(str + 8, 0x50544348) | dbg_wr(str + 4, start) | dbg_wr(str + 12, 0);
    for (int i = 0; i < 4; i++) e |= dbg_wr(str + 48 + 4 * (uint32_t)i, 0);
    return e;
}

static void chan_def(uint8_t *p, int ch, int tx_power) {
    put16(p, ch > 14 ? 5000u + 5u * (uint32_t)ch : ch == 14 ? 2484u : 2407u + 5u * (uint32_t)ch);
    p[2] = ch > 14;
    p[3] = 0;
    p[4] = (uint8_t)tx_power;
    p[5] = 0;
}

static const uint8_t five_ghz[] = { 36, 40, 44, 48, 52, 56, 60, 64, 100, 104, 108, 112, 116, 120, 124, 128,
                                    132, 136, 140, 144, 149, 153, 157, 161, 165 };

static int lmac_up(void) {
    uint8_t c[64], p[256];
    int ok = 0;
    for (int i = 0; i < 3 && !ok; i++) {
        uint8_t s[4] = { 1, 0, 0x20, 0 };
        ok = msg(MM_SET_STACK_START, s, 4, MM_SET_STACK_START + 1, c, 2, 1000) == 0;
    }
    if (!ok) return fail("The Wi-Fi firmware didn't start");
    A.five = c[0];
    if (!msg(MM_GET_FW_VERSION, 0, 0, MM_GET_FW_VERSION + 1, c, 64, 1000)) {
        int n = c[0] > 62 ? 62 : c[0];
        c[1 + n] = 0;
        kprintf("[aic] firmware \"%s\"%s\n", (char *)c + 1, A.five ? ", 5 GHz too" : "");
    }
    memset(p, 0, 24);
    put32(p, 0x0f8f); put32(p + 4, 0x0f0f); put32(p + 8, 0x0c34c008); put32(p + 16, 0x264203);
    if (msg(MM_SET_RF_CALIB, p, 24, MM_SET_RF_CALIB + 1, 0, 0, 5000)) return fail("The Wi-Fi radio didn't calibrate");
    put32(p, 1);
    if (msg(MM_GET_MAC_ADDR, p, 4, MM_GET_MAC_ADDR + 1, c, 6, 1000)) return fail("The Wi-Fi chip didn't tell its address");
    memcpy(A.mac, c, 6);
    if (!(A.mac[0] | A.mac[1] | A.mac[2] | A.mac[3])) {   // no address burnt in: make one up, locally run
        for (int i = 0; i < 6; i++) A.mac[i] = (uint8_t)mini_rand();
        A.mac[0] = (uint8_t)((A.mac[0] & 0xFE) | 2);
    }
    if (msg(MM_RESET, 0, 0, MM_RESET + 1, 0, 0, 1000)) return fail("The Wi-Fi firmware didn't reset");
    msg(MM_VERSION, 0, 0, MM_VERSION + 1, 0, 0, 1000);

    // HT at 20 MHz: short guard interval, LDPC, MCS 0-7. Plenty for a little board.
    memset(p, 0, 112);
    put16(p, 0x0001 | 0x0020);
    p[2] = 3;
    p[3] = 0xFF;
    p[3 + 12] = 1;
    put16(p + 100, 100);
    p[103] = 1;
    if (msg(ME_CONFIG, p, 112, ME_CONFIG + 1, 0, 0, 1000)) return fail("The Wi-Fi firmware didn't take its settings");

    memset(p, 0, 254);
    for (int i = 0; i < 13; i++) chan_def(p + 6 * i, i + 1, 20);
    p[252] = 13;
    if (A.five) {
        for (int i = 0; i < (int)sizeof five_ghz; i++) chan_def(p + 84 + 6 * i, five_ghz[i], 20);
        p[253] = sizeof five_ghz;
    }
    if (msg(ME_CHAN_CONFIG, p, 254, ME_CHAN_CONFIG + 1, 0, 0, 1000)) return fail("The Wi-Fi firmware didn't take the channel list");

    memset(p, 0, 72);
    put32(p + 64, 300); put16(p + 68, 20);
    if (msg(MM_START, p, 72, MM_START + 1, 0, 0, 2000)) return fail("The Wi-Fi radio didn't start");

    memset(p, 0, 10);
    memcpy(p + 2, A.mac, 6);
    if (msg(MM_ADD_IF, p, 10, MM_ADD_IF + 1, c, 2, 1000) || c[0]) return fail("The Wi-Fi interface wouldn't open");
    A.vif = c[1];
    kprintf("[aic] MAC %02x:%02x:%02x:%02x:%02x:%02x, interface %d\n",
            A.mac[0], A.mac[1], A.mac[2], A.mac[3], A.mac[4], A.mac[5], A.vif);
    return 0;
}

static int wlan_tx(netif_t *nif, const void *frame, int len);

static void ready(void) {
    A.stage = B_DONE;
    if (!wlan.name) {
        wlan.name = "wlan0";
        memcpy(wlan.mac, A.mac, 6);
        wlan.tx = wlan_tx;
        wlan.up = 0;
        net_register(&wlan);
    }
    if (A.quiet) { say(WIFI_OFF, "Off"); return; }
    say(WIFI_READY, "Choose a network to join.");
}

static void step(void) {
    uint64_t until = now_ms() + 20;
    while (now_ms() < until && A.stage != B_DONE && A.stage != B_FAILED) {
        int r = 0;
        switch (A.stage) {
        case B_POWER:
            if (sdio_setup()) return;
            A.stage = B_PROBE;
            return;
        case B_PROBE:
            if (probe()) return;
            A.off = 0; A.stage = B_ADID;
            break;
        case B_ADID:
            r = upload_step(A.addr_adid, _binary_fw_adid_8800d80_u02_bin_start,
                            (uint32_t)(_binary_fw_adid_8800d80_u02_bin_end - _binary_fw_adid_8800d80_u02_bin_start));
            if (r > 0) A.stage = B_PATCH;
            break;
        case B_PATCH:
            r = upload_step(A.addr_patch, _binary_fw_patch_8800d80_u02_bin_start,
                            (uint32_t)(_binary_fw_patch_8800d80_u02_bin_end - _binary_fw_patch_8800d80_u02_bin_start));
            if (r > 0) { A.entry = 0; A.pair = 0; A.stage = B_TABLE; }
            break;
        case B_TABLE:
            r = table_step();
            if (r > 0) { kprintf("[aic] Bluetooth patched in\n"); A.bt_in = 1; A.stage = B_WIFI; }
            break;
        case B_WIFI:
            r = upload_step(FW_ADDR, A.fw, A.fwlen);
            if (r > 0) A.stage = B_PATCHCFG;
            break;
        case B_PATCHCFG:
            r = patch_config();
            if (!r) A.stage = B_START;
            break;
        case B_START: {
            uint8_t p[8], o[4] = { 0 };
            put32(p, FW_ADDR); put32(p + 4, 1);
            r = msg(DBG_START_APP, p, 8, DBG_START_APP + 1, o, 4, 1000);
            if (!r) { kprintf("[aic] firmware started (boot status %x)\n", (unsigned)get32(o)); A.t = now_ms() + 100; A.stage = B_BOOT; }
            break;
        }
        case B_BOOT:
            rx_once();
            if (now_ms() < A.t) return;
            A.stage = B_LMAC;
            break;
        case B_LMAC:
            if (lmac_up()) return;
            kprintf("[aic] Wi-Fi up %lu ms after power-on\n", (unsigned long)(now_ms() - A.t0));
            ready();
            return;
        }
        if (r < 0) { fail("Loading the Wi-Fi chip's firmware failed partway"); return; }
    }
}

int aic_start(void) {
    if (A.state >= WIFI_READY || A.state == WIFI_STARTING) return 0;
    A.why[0] = 0;
    if (A.stage == B_DONE) { say(WIFI_READY, "Choose a network to join."); return 0; }
    int going = A.quiet && A.stage != B_IDLE && A.stage != B_FAILED;
    A.quiet = 0;
    A.state = WIFI_STARTING;
    if (going) { snprintf(A.why, sizeof A.why, "Loading the Wi-Fi chip's firmware\x85"); return 0; }
    snprintf(A.why, sizeof A.why, "Loading the Wi-Fi chip's firmware\x85");
    A.stage = B_POWER;
    A.t0 = now_ms();
    shell_request_frame();
    return 0;
}

// Bluetooth's half needs the patch from the same load: 1 once it's in, -1 if it can't be
int aic_bt_ready(void) {
    if (A.bt_in) return 1;
    if (A.stage == B_FAILED) return -1;
    if (A.stage == B_IDLE) { aic_start(); A.quiet = A.state == WIFI_STARTING; A.state = WIFI_OFF; return 0; }
    return 0;
}

// Scanning

static void sort_nets(void) {
    for (int i = 1; i < A.nnets; i++)
        for (int j = i; j > 0 && A.nets[j].rssi > A.nets[j - 1].rssi; j--) {
            wifi_net_t t = A.nets[j]; A.nets[j] = A.nets[j - 1]; A.nets[j - 1] = t;
        }
}

static void scan_result(const uint8_t *p, uint32_t len) {
    if (len < 12) return;
    uint32_t fl = get16(p), freq = get16(p + 4);
    if (12 + fl > len) return;
    int ch = freq >= 5000 ? (int)(freq - 5000) / 5 : freq == 2484 ? 14 : (int)(freq - 2407) / 5;
    wifi_net_t n;
    if (wifi_parse_beacon(ch, (int8_t)p[9], p + 12, (int)fl, &n)) return;
    for (int i = 0; i < A.nnets; i++)
        if (!strcmp(A.nets[i].ssid, n.ssid)) {
            if (n.rssi > A.nets[i].rssi) A.nets[i] = n;
            return;
        }
    if (A.nnets < WIFI_MAXNETS) A.nets[A.nnets++] = n;
}

int aic_scan(void) {
    if (A.state < WIFI_READY || A.scanning) return -1;
    static uint8_t r[376];
    memset(r, 0, sizeof r);
    int n = 0;
    for (int c = 1; c <= 13; c++) chan_def(r + 6 * n++, c, 20);
    if (A.five) for (int i = 0; i < (int)sizeof five_ghz && n < 42; i++) chan_def(r + 6 * n++, five_ghz[i], 20);
    memset(r + 352, 0xFF, 6);
    r[366] = A.vif;
    r[367] = (uint8_t)n;
    r[368] = 1;                       // one SSID, the empty one: everybody answer
    if (A.state != WIFI_CONNECTED) A.nnets = 0;
    A.scanning = 1;
    A.scan_end = now_ms() + 12000;
    if (msg(SCANU_START, r, sizeof r, SCANU_STARTED, 0, 0, 1000)) { A.scanning = 0; return -1; }
    return 0;
}

// Moving frames

static int send_data(const uint8_t *eth, int len) {
    if (len < 14 || len > 1514) return -1;
    uint32_t plen = (uint32_t)len - 14, body = 28 + plen;
    uint8_t *b = txb;
    put16(b, body);
    b[1] &= 0x0F;
    b[2] = 0x01;
    b[3] = crc8(b, 3);
    uint8_t *d = b + 4;           // the host descriptor
    memset(d, 0, 28);
    put16(d, plen);
    memcpy(d + 8, eth, 6);
    memcpy(d + 14, eth + 6, 6);
    d[20] = eth[12]; d[21] = eth[13];
    d[22] = 1;                    // best effort queue
    d[24] = A.vif;
    d[25] = A.sta;
    memcpy(d + 28, eth + 14, plen);
    uint32_t n = pad_out(b, 4 + body);
    if (room(n, 2)) { A.tx_full++; return -1; }
    if (sdio_rw(1, 1, R_WR_FIFO, 0, b, n)) return -1;
    A.tx_frames++;
    return 0;
}

static int wlan_tx(netif_t *nif, const void *frame, int len) {
    (void)nif;
    if (A.state != WIFI_CONNECTED) return -1;
    return send_data(frame, len);
}

static void eapol_input(const uint8_t *b, int len);

static void frame_in(const uint8_t *eth, int len) {
    A.rx_frames++;
    if (eth[12] == 0x88 && eth[13] == 0x8E) { eapol_input(eth + 14, len - 14); return; }
    if (A.state == WIFI_CONNECTED) net_rx(&wlan, eth, len);
}

static uint8_t ethb[1600];

// one MSDU behind its LLC/SNAP header, as an Ethernet frame
static void msdu(const uint8_t *da, const uint8_t *sa, const uint8_t *llc, int len) {
    if (len < 8 || len - 8 + 14 > (int)sizeof ethb) return;
    if (llc[0] != 0xAA || llc[1] != 0xAA || llc[2] != 0x03) return;
    memcpy(ethb, da, 6);
    memcpy(ethb + 6, sa, 6);
    memcpy(ethb + 12, llc + 6, 2);
    memcpy(ethb + 14, llc + 8, (size_t)(len - 8));
    frame_in(ethb, 14 + len - 8);
}

// Data arrives as the 802.11 frame behind a 60-byte receive header
static void data_in(const uint8_t *p, uint32_t len) {
    const uint8_t *f = p + 60;
    if (!(p[48] & 0x40) || len < 24 || (f[0] & 0x0F) != 0x08) return;
    int decr = (p[36] >> 2) & 7, hdr = 24, amsdu = 0;
    if (f[0] & 0x80) { hdr = 26; amsdu = f[24] & 0x80; }
    if (f[1] & 0x80) hdr += 4;
    hdr += decr == 2 || decr == 3 ? 8 : decr == 1 ? 4 : 0;
    if ((int)len <= hdr) return;
    const uint8_t *da = f + 4, *sa = (f[1] & 3) == 2 ? f + 16 : f + 10;
    A.rssi = (int8_t)p[17];
    if (!amsdu) { msdu(da, sa, f + hdr, (int)len - hdr); return; }
    for (int o = hdr; o + 14 <= (int)len; ) {
        const uint8_t *s = f + o;
        int sl = s[12] << 8 | s[13];
        if (o + 14 + sl > (int)len) break;
        msdu(s, s + 6, s + 14, sl);
        o += (14 + sl + 3) & ~3;
    }
}

// Joining, and the WPA2 handshake (the chip keeps the keys once Mini hands them over)

static void eapol_send(uint16_t key_info, const uint8_t *kd, int kdlen) {
    uint8_t f[14 + 4 + EAPOL_KEY_FIXED + 32];
    int total = EAPOL_KEY_FIXED + kdlen;
    memset(f, 0, sizeof f);
    memcpy(f, A.bss.bssid, 6);
    memcpy(f + 6, A.mac, 6);
    f[12] = 0x88; f[13] = 0x8E;
    uint8_t *b = f + 14;
    b[0] = EAPOL_VERSION; b[1] = EAPOL_TYPE_KEY; b[2] = (uint8_t)(total >> 8); b[3] = (uint8_t)total;
    struct eapol_key *k = (struct eapol_key *)(b + 4);
    k->desc_type = EAPOL_DESC_RSN;
    k->key_info = (uint16_t)(key_info >> 8 | key_info << 8);
    memcpy(k->replay, A.replay, 8);
    memcpy(k->nonce, A.snonce, 32);
    k->data_len = (uint16_t)(kdlen >> 8 | kdlen << 8);
    if (kdlen) memcpy(k->data, kd, (size_t)kdlen);
    wpa_eapol_mic(A.ptk, key_info & KI_DESC_VER, b, (uint32_t)(4 + total), k->mic);
    send_data(f, 14 + 4 + total);
}

static void take_gtk(const uint8_t *kd, int len) {
    for (int o = 0; o + 2 <= len; ) {
        int id = kd[o], l = kd[o + 1];
        if (o + 2 + l > len) break;
        if (id == 0xDD && l >= 6 && kd[o + 2] == 0 && kd[o + 3] == 0x0F && kd[o + 4] == 0xAC && kd[o + 5] == 1) {
            A.gtk_id = kd[o + 6] & 3;
            A.gtk_len = l - 6 > 32 ? 32 : l - 6;
            memcpy(A.gtk, kd + o + 8, (size_t)A.gtk_len);
        }
        o += 2 + l;
    }
}

void crypto_rand_bytes(void *out, uint32_t n);

static void eapol_input(const uint8_t *b, int len) {
    A.eapol++;
    if (len < 4 || b[1] != EAPOL_TYPE_KEY) return;
    int el = 4 + (b[2] << 8 | b[3]);    // the radio may leave a MIC trailer on
    if (el > len || el < 4 + EAPOL_KEY_FIXED) return;
    len = el;
    const struct eapol_key *k = (const struct eapol_key *)(b + 4);
    uint16_t ki = (uint16_t)(k->key_info >> 8 | k->key_info << 8);
    uint16_t kdl = (uint16_t)(k->data_len >> 8 | k->data_len << 8);
    int ver = ki & KI_DESC_VER;
    if (4 + EAPOL_KEY_FIXED + kdl > len || !(ki & KI_PAIRWISE)) return;
    if (!(ki & KI_MIC)) {
        memcpy(A.anonce, k->nonce, 32);
        memcpy(A.replay, k->replay, 8);
        crypto_rand_bytes(A.snonce, 32);
        wpa_ptk(A.pmk, A.bss.bssid, A.mac, A.anonce, A.snonce, A.ptk);
        eapol_send((uint16_t)(KI_PAIRWISE | KI_MIC | ver), A.rsn_ie, A.rsn_len);
        A.hs = 2;
        kprintf("[wifi] handshake: message 1 in, 2 out\n");
        return;
    }
    if (!wpa_eapol_mic_ok(A.ptk, ver, b, (uint32_t)len)) { A.hs_fail = 1; kprintf("[wifi] handshake: message 3's MIC is wrong\n"); return; }
    if (memcmp(k->replay, A.replay, 8) <= 0) return;
    memcpy(A.replay, k->replay, 8);
    memcpy(A.gtk_rsc, k->rsc, 8);
    if (kdl) {
        uint8_t plain[160];
        if (ki & KI_ENCRYPTED) {
            if (kdl > sizeof plain + 8 || aes_key_unwrap(A.ptk + 16, k->data, kdl, plain)) { A.hs_fail = 1; return; }
            take_gtk(plain, kdl - 8);
        } else take_gtk(k->data, kdl);
    }
    memset(A.snonce, 0, 32);
    eapol_send((uint16_t)(KI_PAIRWISE | KI_MIC | KI_SECURE | ver), 0, 0);
    A.hs = 4;
    A.keys_due = 1;
    A.keys_at = now_ms() + 30;            // let message 4 leave before its key lands
    kprintf("[wifi] handshake: message 3 in, 4 out (group key %d, %d bytes)\n", A.gtk_id, A.gtk_len);
}

static int add_key(int idx, int sta, int pairwise, int cipher, const uint8_t *key, int klen) {
    uint8_t r[44], c[2] = { 1, 0 };
    memset(r, 0, sizeof r);
    r[0] = (uint8_t)idx;
    r[1] = (uint8_t)sta;
    r[4] = (uint8_t)klen;
    memcpy(r + 8, key, (size_t)klen);
    r[40] = (uint8_t)cipher;
    r[41] = A.vif;
    r[43] = (uint8_t)pairwise;
    if (msg(MM_KEY_ADD, r, sizeof r, MM_KEY_ADD + 1, c, 2, 2000)) return -1;
    return c[0];
}

static int open_port(void) {
    uint8_t r[2] = { A.sta, 1 };
    return msg(ME_SET_CONTROL_PORT, r, 2, ME_SET_CONTROL_PORT + 1, 0, 0, 2000);
}

struct kept { char ssid[33]; uint8_t pmk[32]; uint8_t open; };
static int left_on_purpose;

void aic_disconnect(void);

static int join(const wifi_net_t *n, const uint8_t *pmk) {
    if (A.state >= WIFI_CONNECTING) aic_disconnect();
    A.bss = *n;
    snprintf(A.ssid, sizeof A.ssid, "%s", n->ssid);
    A.hs = 0; A.hs_fail = 0; A.keys_due = 0; A.want_up = 0; A.gtk_len = 0;
    memset(A.replay, 0, 8);
    left_on_purpose = 0;
    char w[120];
    snprintf(w, sizeof w, "Joining %s\x85", n->ssid);
    say(WIFI_CONNECTING, w);

    static uint8_t r[320];
    memset(r, 0, sizeof r);
    int sl = (int)strlen(A.ssid);
    r[0] = (uint8_t)sl;
    memcpy(r + 1, A.ssid, (size_t)sl);
    memcpy(r + 34, n->bssid, 6);
    chan_def(r + 40, n->channel, 0);
    r[52] = 0x88; r[53] = 0x8E;
    r[61] = A.vif;
    if (n->security == WIFI_SEC_WPA2) {
        memcpy(A.pmk, pmk, 32);
        static const uint8_t base[22] = { 48, 20, 1, 0, 0, 0x0F, 0xAC, 4, 1, 0, 0, 0x0F, 0xAC, 4, 1, 0, 0, 0x0F, 0xAC, 2, 0, 0 };
        memcpy(A.rsn_ie, base, sizeof base);
        A.rsn_ie[7] = n->group == 2 ? 2 : 4;
        A.rsn_len = sizeof base;
        put32(r + 48, PORT_HOST | WPA_IN_USE);
        put16(r + 54, (uint32_t)A.rsn_len);
        memcpy(r + 64, A.rsn_ie, (size_t)A.rsn_len);
    }
    uint8_t c[1] = { 1 };
    A.deadline = now_ms() + 15000;
    if (msg(SM_CONNECT, r, sizeof r, SM_CONNECT + 1, c, 1, 3000) || c[0]) {
        say(WIFI_READY, "The Wi-Fi firmware wouldn't start joining");
        return -1;
    }
    return 0;
}

int aic_connect(const char *ssid, const char *pass) {
    if (A.state < WIFI_READY) return -1;
    const wifi_net_t *n = 0;
    for (int i = 0; i < A.nnets; i++) if (!strcmp(A.nets[i].ssid, ssid)) n = &A.nets[i];
    if (!n) { say(WIFI_READY, "That network isn't in range"); return -1; }
    if (n->security == WIFI_SEC_OTHER) { say(WIFI_READY, "That network's security isn't one Mini can join yet"); return -1; }
    uint8_t pmk[32] = { 0 };
    if (n->security == WIFI_SEC_WPA2) {
        if (!pass || strlen(pass) < 8) { say(WIFI_READY, "A WPA2 password has at least 8 characters"); return -1; }
        uint64_t t = now_ms();
        wpa_pmk(pass, ssid, pmk);
        kprintf("[wifi] key from the password in %lu ms\n", (unsigned long)(now_ms() - t));
    }
    return join(n, pmk);
}

void aic_disconnect(void) {
    if (A.state < WIFI_CONNECTING) return;
    wlan.up = 0; wlan.ip = 0;
    A.state = WIFI_READY;
    uint8_t r[4] = { 3, 0, A.vif, 0 };
    msg(SM_DISCONNECT, r, 4, SM_DISCONNECT + 1, 0, 0, 2000);
    say(WIFI_READY, "Disconnected");
}

void aic_leave(void) {
    aic_disconnect();
    left_on_purpose = 1;
    keep_put("wifi", 0, -1);
}

void aic_stop(void) {
    if (A.state < WIFI_READY) return;
    if (A.state >= WIFI_CONNECTING) aic_disconnect();
    A.nnets = 0; A.scanning = 0;
    say(WIFI_OFF, "Off");
}

static void rejoin(void) {
    struct kept k;
    if (left_on_purpose || A.state != WIFI_READY || keep_get("wifi", &k, sizeof k) != (int)sizeof k) return;
    k.ssid[32] = 0;
    for (int i = 0; i < A.nnets; i++)
        if (!strcmp(A.nets[i].ssid, k.ssid) && (A.nets[i].security == WIFI_SEC_OPEN) == (k.open != 0)) {
            kprintf("[wifi] joining %s again\n", k.ssid);
            join(&A.nets[i], k.pmk);
            return;
        }
}

// What the firmware tells us

static void msg_in(const uint8_t *m, uint32_t len) {
    if (len < 12) return;
    uint16_t id = get16(m);
    uint32_t plen = get16(m + 6);
    const uint8_t *p = m + 12;
    if (12 + plen > len) plen = len - 12;
    A.msgs++;
    if (A.wait_id && id == A.wait_id) {
        A.cfm_len = plen > sizeof A.cfm ? (int)sizeof A.cfm : (int)plen;
        memcpy(A.cfm, p, (size_t)A.cfm_len);
        A.got = 1;
        return;
    }
    switch (id) {
    case SCANU_RESULT:
        scan_result(p, plen);
        break;
    case SCANU_DONE:
        if (!A.scanning) break;
        A.scanning = 0;
        sort_nets();
        kprintf("[wifi] scan done: %d networks\n", A.nnets);
        shell_request_frame();
        break;
    case SM_CONNECT_IND:
        if (plen < 12 || A.state != WIFI_CONNECTING) break;
        if (get16(p) == 0) {
            A.sta = p[10];
            kprintf("[wifi] associated with %s (channel %d)\n", A.ssid, A.bss.channel);
            if (A.bss.security == WIFI_SEC_OPEN) A.want_up = 1;
            else { A.hs = 1; A.deadline = now_ms() + 8000; }
        } else {
            char w[120];
            snprintf(w, sizeof w, "Couldn't join %s (status %d)", A.ssid, get16(p));
            say(WIFI_READY, w);
        }
        break;
    case SM_DISCONNECT_IND: {
        int reason = plen >= 2 ? get16(p) : 0;
        if (A.state >= WIFI_CONNECTING) {
            char w[120];
            if (A.state == WIFI_CONNECTING && (reason == 15 || reason == 2 || reason == 23))
                snprintf(w, sizeof w, "Wrong password for %s", A.ssid);
            else snprintf(w, sizeof w, "Disconnected from %s (reason %d)", A.ssid, reason);
            wlan.up = 0; wlan.ip = 0;
            say(WIFI_READY, w);
        }
        break;
    }
    }
}

void aic_poll(void) {
    if (A.busy || (A.state == WIFI_OFF && A.stage != B_DONE && !A.quiet)) return;
    A.busy = 1;
    if (A.stage != B_DONE) { step(); A.busy = 0; return; }
    for (int i = 0; i < 8 && rx_once(); i++) {}
    if (A.state == WIFI_OFF) { A.busy = 0; return; }
    if (A.scanning && now_ms() > A.scan_end) A.scanning = 0;
    static int was_scanning;
    static uint64_t retry_at;
    if (A.state == WIFI_READY && !left_on_purpose) {
        if (was_scanning && !A.scanning) rejoin();
        else if (!A.scanning && now_ms() > retry_at && keep_get("wifi", 0, 0) >= 0) {
            retry_at = now_ms() + 30000;
            aic_scan();
        }
    }
    was_scanning = A.scanning;
    if (A.state == WIFI_CONNECTING) {
        if (A.hs_fail) {
            A.hs_fail = 0;
            aic_disconnect();
            keep_put("wifi", 0, -1);
            say(WIFI_READY, "Wrong password");
        } else if (A.keys_due && now_ms() >= A.keys_at) {
            A.keys_due = 0;
            int a = add_key(0, A.sta, 1, CIPHER_CCMP, A.ptk + 32, 16);
            int b = A.gtk_len ? add_key(A.gtk_id, 0xFF, 0, A.gtk_len == 32 ? CIPHER_TKIP : CIPHER_CCMP, A.gtk, A.gtk_len) : 0;
            if (a || b) { aic_disconnect(); say(WIFI_READY, "The Wi-Fi firmware refused the keys"); }
            else A.want_up = 1;
        } else if (A.want_up) {
            A.want_up = 0;
            open_port();
            wlan.up = 1;
            struct kept k;
            memset(&k, 0, sizeof k);
            snprintf(k.ssid, sizeof k.ssid, "%s", A.ssid);
            memcpy(k.pmk, A.pmk, 32);
            k.open = A.bss.security == WIFI_SEC_OPEN;
            keep_put("wifi", &k, sizeof k);
            char w[120];
            snprintf(w, sizeof w, "Connected to %s", A.ssid);
            say(WIFI_CONNECTED, w);
        } else if (now_ms() > A.deadline) {
            int was_hs = A.hs;
            aic_disconnect();
            say(WIFI_READY, was_hs ? "The network didn't finish the handshake: check the password" : "The network didn't answer");
        }
    }
    A.busy = 0;
}

int aic_state(void) { return A.state; }
const char *aic_why(void) { return A.why; }
const char *aic_ssid(void) { return A.state >= WIFI_CONNECTING ? A.ssid : ""; }
int aic_rssi(void) { return A.rssi; }
netif_t *aic_netif(void) { return wlan.name ? &wlan : 0; }
int aic_scanning(void) { return A.scanning; }
int aic_nets(const wifi_net_t **out) { *out = A.nets; return A.nnets; }

int aic_debug(char *out, int cap) {
    static const char *const stage[] = { "idle", "power", "probe", "adid", "patch", "table", "wifi fw",
                                         "patch cfg", "start", "boot", "lmac", "up", "failed" };
    int n = snprintf(out, (size_t)cap, "wifi: AIC8800D80 rev %x%s, stage %s, state %d (%s), vif %d sta %d, "
                     "msgs %u rx %u tx %u (full %u, rx errors %u), eapol %u, hs %d\n",
                     (unsigned)A.rev, A.chip_h ? " H" : "", stage[A.stage], A.state, A.why, A.vif, A.sta,
                     (unsigned)A.msgs, (unsigned)A.rx_frames, (unsigned)A.tx_frames, (unsigned)A.tx_full,
                     (unsigned)A.rx_err, (unsigned)A.eapol, A.hs);
    if (n > 0 && n < cap) n += sdio_debug(out + n, cap - n);
    return n;
}

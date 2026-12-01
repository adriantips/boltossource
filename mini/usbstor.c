#include <stdint.h>
#include "mini.h"
#include "fs.h"
#include "usbstor.h"
#include "kprintf.h"
#include "string.h"
#include "stdio.h"

// USB sticks and card readers: Bulk-Only Transport, the six SCSI commands a FAT needs,
// and a mount at /USB once the stick has woken up.

#define MAX_SECS 128   // 64 KB per READ(10)/WRITE(10), which every stick takes

enum { ST_NONE, ST_WAKING, ST_MOUNTED, ST_IDLE };

static struct {
    int slot, state, ifc, ep_in, ep_out;
    int lun, maxlun, luns_known, inq, ptype;
    int ready, dead, busy, fails, said;
    uint32_t tag;
    uint64_t next, since, blocks;
    uint32_t bsize;
    char name[48], vendor[9], product[17], label[12];
    uint8_t sense[3];
    uint64_t rd_bytes, wr_bytes, rd_us, wr_us;
    uint32_t errors, resets;
} S = { .slot = -1 };

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void put_le32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

int usbstor_slot(void) { return S.slot; }

// The BOT spec's reset recovery: class reset, then both pipes back to DATA0.
static void reset_recovery(void) {
    S.resets++;
    int a = usbh_ctrl(S.slot, 0x21, 0xFF, 0, (uint16_t)S.ifc, 0, 0);
    int b = usbh_clear_halt(S.slot, S.ep_in, 1);
    int c = usbh_clear_halt(S.slot, S.ep_out, 0);
    if (a < 0 && b < 0 && c < 0) S.dead = 1;   // nobody home: probably pulled out mid-sentence
}

// One command: CBW out, data either way, CSW back. 0 is good, 1 is "ask me why", -1 the pipe broke.
static int bot(const uint8_t *cdb, int cdblen, int in, void *data, uint32_t len) {
    if (S.dead) return -1;
    uint8_t cbw[31], csw[13];
    memset(cbw, 0, sizeof cbw);
    put_le32(cbw, 0x43425355u);
    put_le32(cbw + 4, ++S.tag);
    put_le32(cbw + 8, len);
    cbw[12] = in ? 0x80 : 0;
    cbw[13] = (uint8_t)S.lun;
    cbw[14] = (uint8_t)cdblen;
    memcpy(cbw + 15, cdb, (size_t)cdblen);
    if (usbh_bulk(S.slot, S.ep_out, 0, cbw, 31) != 31) { reset_recovery(); return -1; }
    if (len) {
        int r = usbh_bulk(S.slot, in ? S.ep_in : S.ep_out, in, data, (int)len);
        if (r < 0 && r != USBH_STALL) { reset_recovery(); return -1; }
    }
    int r = usbh_bulk(S.slot, S.ep_in, 1, csw, 13);
    if (r == USBH_STALL) r = usbh_bulk(S.slot, S.ep_in, 1, csw, 13);
    if (r != 13 || le32(csw) != 0x53425355u || le32(csw + 4) != S.tag || csw[12] > 1) { reset_recovery(); return -1; }
    return csw[12];
}

static int request_sense(void) {
    uint8_t cdb[6] = { 0x03, 0, 0, 0, 18, 0 }, s[18];
    memset(s, 0, sizeof s);
    if (bot(cdb, 6, 1, s, 18) != 0) return -1;
    S.sense[0] = s[2] & 0xF; S.sense[1] = s[12]; S.sense[2] = s[13];
    return S.sense[0];
}

// A command that shrugs off UNIT ATTENTION (the stick saying "I was just reset") and a broken pipe or two.
static int scsi(const uint8_t *cdb, int cdblen, int in, void *data, uint32_t len) {
    for (int tries = 0; tries < 3 && !S.dead; tries++) {
        int r = bot(cdb, cdblen, in, data, len);
        if (r == 0) return 0;
        if (r < 0) continue;
        if (request_sense() != 6) return -1;
    }
    return -1;
}

static int rw(int write, uint64_t lba, uint8_t *buf, uint32_t n) {
    if (!S.ready || S.dead || S.busy || lba + n > S.blocks) return -1;
    S.busy = 1;
    uint64_t t0 = now_us();
    int err = 0;
    uint32_t done = 0;
    while (done < n && !err) {
        uint32_t k = n - done > MAX_SECS ? MAX_SECS : n - done, at = (uint32_t)(lba + done);
        uint8_t cdb[10] = { write ? 0x2A : 0x28, 0, (uint8_t)(at >> 24), (uint8_t)(at >> 16), (uint8_t)(at >> 8),
                            (uint8_t)at, 0, (uint8_t)(k >> 8), (uint8_t)k, 0 };
        err = scsi(cdb, 10, !write, buf + (uint64_t)done * 512, k * 512);
        if (!err) done += k;
    }
    uint64_t dt = now_us() - t0;
    if (write) { S.wr_bytes += (uint64_t)done * 512; S.wr_us += dt; }
    else       { S.rd_bytes += (uint64_t)done * 512; S.rd_us += dt; }
    if (err) {
        S.errors++;
        kprintf("[usb] stick %s of %u sectors at %lu failed (sense %x/%02x/%02x)%s\n", write ? "write" : "read",
                (unsigned)n, (unsigned long)lba, S.sense[0], S.sense[1], S.sense[2],
                write && S.sense[0] == 7 ? ": it's write-protected" : "");
    }
    S.busy = 0;
    return err ? -1 : 0;
}

static int stick_read(uint64_t lba, void *buf, uint32_t n) { return rw(0, lba, buf, n); }
static int stick_write(uint64_t lba, const void *buf, uint32_t n) { return rw(1, lba, (uint8_t *)buf, n); }
static const blkdev_t stick = { "The USB stick", stick_read, stick_write };

int usbstor_probe(int slot, const char *name, const uint8_t *d, int len) {
    int ifc = -1, bot_if = 0, in = 0, out = 0, saw = 0;
    for (int o = 0; o + 2 <= len && d[o] >= 2; o += d[o]) {
        const uint8_t *x = d + o;
        if (x[1] == 4 && x[0] >= 9) {
            if (bot_if && in && out) break;   // the first Bulk-Only interface with both pipes wins
            if (x[5] == 8) saw = 1;
            bot_if = x[3] == 0 && x[5] == 8 && x[7] == 0x50;
            ifc = x[2]; in = out = 0;
        } else if (x[1] == 5 && x[0] >= 7 && bot_if && (x[3] & 3) == 2) {
            if (x[2] & 0x80) { if (!in) in = x[2] & 15; }
            else if (!out) out = x[2] & 15;
        }
    }
    if (!bot_if || !in || !out) {
        if (saw) kprintf("[usb] %s: mass storage, but not the Bulk-Only kind Mini speaks\n", name);
        return 0;
    }
    if (S.slot >= 0) {
        kprintf("[usb] %s: a second stick; Mini mounts one at a time, so this one waits\n", name);
        return 1;
    }
    memset(&S, 0, sizeof S);
    S.slot = slot; S.ifc = ifc; S.ep_in = in; S.ep_out = out;
    S.state = ST_WAKING; S.next = S.since = now_ms();
    snprintf(S.name, sizeof S.name, "%s", name);
    kprintf("[usb] %s: mass storage on interface %d (bulk in %d, out %d)\n", name, ifc, in, out);
    return 1;
}

void usbstor_gone(int slot) {
    if (S.slot < 0 || slot != S.slot) return;
    if (S.state == ST_MOUNTED) { fs_detach(); shell_toast("USB stick removed", S.label[0] ? S.label : S.name); }
    S.slot = -1; S.state = ST_NONE; S.ready = 0;
}

static void trim(char *dst, const uint8_t *src, int n) {
    int k = 0;
    for (int i = 0; i < n; i++) dst[k++] = src[i] >= 32 && src[i] < 127 ? (char)src[i] : ' ';
    while (k && dst[k - 1] == ' ') k--;
    dst[k] = 0;
}

static void give_up(const char *why) {
    kprintf("[usb] %s: %s\n", S.name, why);
    S.state = ST_IDLE;
}

static void next_lun(void) {
    if (!S.maxlun) return;
    S.lun = (S.lun + 1) % (S.maxlun + 1);
    S.inq = 0;
}

// A little at a time from usbh_poll: sticks can take a second or two before they'll talk sectors.
static void bring_up(void) {
    uint8_t cdb[16], b[36];
    if (!S.luns_known) {
        uint8_t m = 0;
        S.maxlun = usbh_ctrl(S.slot, 0xA1, 0xFE, 0, (uint16_t)S.ifc, &m, 1) == 1 && m < 16 ? m : 0;   // a STALL means one LUN
        S.luns_known = 1;
    }
    if (!S.inq) {
        memset(cdb, 0, sizeof cdb); cdb[0] = 0x12; cdb[4] = 36;
        memset(b, 0, sizeof b);
        int r = bot(cdb, 6, 1, b, 36);
        if (r < 0) { if (++S.fails >= 6 || S.dead) give_up("stopped answering"); return; }
        if (r) { request_sense(); return; }
        S.inq = 1;
        S.ptype = b[0] & 0x1F;
        trim(S.vendor, b + 8, 8); trim(S.product, b + 16, 16);
        if (S.ptype != 0 && S.ptype != 0x0E) {
            if (!S.maxlun) { give_up("not a disk (an optical drive, maybe)"); return; }
            next_lun();
            return;
        }
    }
    memset(cdb, 0, sizeof cdb);
    int r = bot(cdb, 6, 0, 0, 0);   // TEST UNIT READY
    if (r < 0) { if (++S.fails >= 6 || S.dead) give_up("stopped answering"); return; }
    if (r) {
        int key = request_sense();
        if (key == 2 && S.sense[1] == 0x3A) {
            if (!S.said) { S.said = 1; kprintf("[usb] %s: no card in it, waiting for one\n", S.name); }
            next_lun();
        }
        return;   // not ready yet, or "I was just plugged in": ask again in a moment
    }
    memset(cdb, 0, sizeof cdb); cdb[0] = 0x25;
    if (scsi(cdb, 10, 1, b, 8)) { if (++S.fails >= 6 || S.dead) give_up("won't say how big it is"); return; }
    uint64_t last = be32(b);
    uint32_t bs = be32(b + 4);
    if (last == 0xFFFFFFFFu) {   // bigger than READ CAPACITY(10) can say
        uint8_t c[32];
        memset(cdb, 0, sizeof cdb); cdb[0] = 0x9E; cdb[1] = 0x10; cdb[13] = 32;
        if (scsi(cdb, 16, 1, c, 32)) { give_up("won't say how big it is"); return; }
        last = (uint64_t)be32(c) << 32 | be32(c + 4);
        bs = be32(c + 8);
    }
    S.blocks = last + 1; S.bsize = bs;
    kprintf("[usb] %s: \"%s %s\", %lu MiB, LUN %d, ready after %lu ms\n", S.name, S.vendor, S.product,
            (unsigned long)(S.blocks * bs >> 20), S.lun, (unsigned long)(now_ms() - S.since));
    if (bs != 512) {
        give_up("its sectors aren't 512 bytes, and Mini's FAT only knows those");
        shell_toast("USB stick connected", "Its sectors are too big for Mini");
        return;
    }
    if (S.blocks > 0x100000000ull) S.blocks = 0x100000000ull;   // READ(10) reaches 2 TiB, plenty for FAT32
    S.ready = 1;
    if (fs_attach(&stick, S.label, sizeof S.label)) {
        give_up(fs_why());
        shell_toast("USB stick connected", fs_why());
        return;
    }
    S.state = ST_MOUNTED;
    shell_toast("USB stick connected", S.label[0] ? S.label : S.name);
}

void usbstor_poll(void) {
    if (S.slot < 0 || S.state != ST_WAKING || S.busy || now_ms() < S.next) return;
    S.next = now_ms() + (now_ms() - S.since < 10000 ? 250 : 1000);
    bring_up();
}

int usbstor_debug(char *out, int cap) {
    if (cap <= 1) return 0;
    int n;
    if (S.slot < 0) n = snprintf(out, (size_t)cap, "stick: none\n");
    else {
        static const char *st[] = { "none", "waking up", "mounted at /USB", "idle" };
        uint64_t rk = S.rd_us ? S.rd_bytes * 1000000 / S.rd_us >> 10 : 0, wk = S.wr_us ? S.wr_bytes * 1000000 / S.wr_us >> 10 : 0;
        n = snprintf(out, (size_t)cap, "stick: %s (\"%s %s\"), %s, LUN %d of %d, %lu sectors of %u, read %lu KiB (%lu KiB/s), "
                     "wrote %lu KiB (%lu KiB/s), errors %u, resets %u, sense %x/%02x/%02x\n",
                     S.name, S.vendor, S.product, st[S.state], S.lun, S.maxlun + 1, (unsigned long)S.blocks, (unsigned)S.bsize,
                     (unsigned long)(S.rd_bytes >> 10), (unsigned long)rk, (unsigned long)(S.wr_bytes >> 10), (unsigned long)wk,
                     (unsigned)S.errors, (unsigned)S.resets, S.sense[0], S.sense[1], S.sense[2]);
    }
    return n < cap ? n : cap - 1;
}

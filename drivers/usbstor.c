// USB mass storage, bulk-only transport with SCSI on top.
#include <stdint.h>
#include <stddef.h>
#include "usb.h"
#include "blk.h"
#include "string.h"
#include "kprintf.h"

#define CBW_SIG   0x43425355u
#define CSW_SIG   0x53425355u
#define CBW_LEN   31
#define CSW_LEN   13

#define SCSI_TEST_UNIT_READY  0x00
#define SCSI_REQUEST_SENSE    0x03
#define SCSI_INQUIRY          0x12
#define SCSI_READ_CAPACITY10  0x25
#define SCSI_READ10           0x28
#define SCSI_WRITE10          0x2A

#define MAX_SECTORS   64

#define MAX_STOR      4

typedef struct {
    int        used;
    struct usbdev   *dev;
    struct usb_pipe *in, *out;
    uint16_t   vendor, product;
    uint8_t    iface;
    uint32_t   tag;
    uint64_t   blocks;
    uint32_t   block_size;
    char       model[48];
    char       name[8];
} stor_t;

static stor_t g_stor[MAX_STOR];
static int    g_count;

static void be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)v;
}
static void be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v;
}
static uint32_t rd_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}
static void put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int bot_command(stor_t *s, const uint8_t *cdb, uint8_t cdb_len,
                       int dir_in, void *data, uint32_t data_len) {
    uint8_t cbw[CBW_LEN];
    memset(cbw, 0, sizeof cbw);
    uint32_t tag = ++s->tag;
    put_le32(cbw + 0, CBW_SIG);
    put_le32(cbw + 4, tag);
    put_le32(cbw + 8, data_len);
    cbw[12] = dir_in ? 0x80 : 0x00;
    cbw[13] = 0;
    cbw[14] = cdb_len & 0x1F;
    memcpy(cbw + 15, cdb, cdb_len > 16 ? 16 : cdb_len);

    if (usb_xfer(s->out, cbw, CBW_LEN, 0) != CBW_LEN) return -1;

    // a failed data phase has already had its stall cleared by usb_xfer
    int moved = 0;
    if (data_len) moved = usb_xfer(dir_in ? s->in : s->out, data, data_len, 0);

    uint8_t csw[CSW_LEN];
    memset(csw, 0, sizeof csw);
    int got = usb_xfer(s->in, csw, CSW_LEN, 0);
    if (got < 0) got = usb_xfer(s->in, csw, CSW_LEN, 0);
    if (got != CSW_LEN) return -1;
    if (rd_le32(csw + 0) != CSW_SIG) return -1;
    if (rd_le32(csw + 4) != tag || csw[12] == 2) {
        usb_control(s->dev, 0x21, 0xFF, 0, s->iface, NULL, 0);   // bulk-only reset, then unstick both ends
        usb_pipe_reset(s->in);
        usb_pipe_reset(s->out);
        return -1;
    }
    if (csw[12] != 0) return 1;
    if (data_len && moved < 0) return 1;
    return 0;
}

static int sense_key(stor_t *s) {
    uint8_t cdb[6] = { SCSI_REQUEST_SENSE, 0, 0, 0, 18, 0 };
    uint8_t sense[18];
    memset(sense, 0, sizeof sense);
    if (bot_command(s, cdb, 6, 1, sense, sizeof sense) != 0) return -1;
    return sense[2] & 0x0F;
}

static int wait_ready(stor_t *s) {
    uint8_t cdb[6] = { SCSI_TEST_UNIT_READY, 0, 0, 0, 0, 0 };
    for (int i = 0; i < 20; i++) {
        int rc = bot_command(s, cdb, 6, 0, NULL, 0);
        if (rc == 0) return 0;
        if (rc < 0) return -1;
        int k = sense_key(s);
        if (k == 2) continue;
        if (k == 6) continue;
        if (k == 3) continue;
        return -1;
    }
    return -1;
}

static int rw(stor_t *s, uint64_t lba, uint32_t count, void *buf, int write) {
    uint8_t *p = (uint8_t *)buf;
    while (count) {
        uint32_t n = count > MAX_SECTORS ? MAX_SECTORS : count;
        uint8_t cdb[10];
        memset(cdb, 0, sizeof cdb);
        cdb[0] = write ? SCSI_WRITE10 : SCSI_READ10;
        be32(cdb + 2, (uint32_t)lba);
        be16(cdb + 7, (uint16_t)n);
        if (bot_command(s, cdb, 10, write ? 0 : 1, p, n * s->block_size) != 0)
            return -1;
        lba += n; count -= n; p += (uint64_t)n * s->block_size;
    }
    return 0;
}

static int stor_read(blkdev_t *b, uint64_t lba, uint32_t count, void *buf) {
    return rw((stor_t *)b->drv, lba, count, buf, 0);
}
static int stor_write(blkdev_t *b, uint64_t lba, uint32_t count, const void *buf) {
    return rw((stor_t *)b->drv, lba, count, (void *)buf, 1);
}

static int stor_probe(const struct usb_iface *f, const struct usb_id *id) {
    (void)id;
    if (g_count >= MAX_STOR) return -1;
    struct usb_ep eps[4];
    int n = usb_find_eps(f, f->num, 0, eps, 4);
    struct usb_ep *bi = usb_pick_ep(eps, n, 2, 1), *bo = usb_pick_ep(eps, n, 2, 0);
    if (!bi || !bo) {
        kprintf("[xhci] slot %u: mass storage with no bulk pair\n", usb_slot(f->dev));
        return -1;
    }
    struct usb_ep want[2] = { *bi, *bo };
    want[0].depth = want[1].depth = 1;
    want[0].bufsz = want[1].bufsz = 64 * 1024;
    if (usb_open(f->dev, want, 2) != 0) return -1;

    stor_t *s = &g_stor[g_count];
    memset(s, 0, sizeof *s);
    s->dev = f->dev; s->in = want[0].pipe; s->out = want[1].pipe;
    s->vendor = f->vendor; s->product = f->product; s->iface = f->num;
    s->block_size = BLK_SECTOR;

    uint8_t maxlun = 0;
    if (usb_control(s->dev, 0xA1, 0xFE, 0, s->iface, &maxlun, 1) != 1)
        maxlun = 0;

    uint8_t inq[36];
    memset(inq, 0, sizeof inq);
    uint8_t cdb_inq[6] = { SCSI_INQUIRY, 0, 0, 0, 36, 0 };
    if (bot_command(s, cdb_inq, 6, 1, inq, sizeof inq) != 0) {
        kprintf("[usbstor] %x:%x did not answer INQUIRY\n", s->vendor, s->product);
        return -1;
    }
    {
        int n = 0;
        for (int i = 8; i < 32 && n < (int)sizeof s->model - 2; i++) {
            char c = (char)inq[i];
            if (c < 32 || c > 126) c = ' ';
            if (c == ' ' && (n == 0 || s->model[n - 1] == ' ')) continue;
            s->model[n++] = c;
        }
        while (n > 0 && s->model[n - 1] == ' ') n--;
        s->model[n] = 0;
        if (!n) strncpy(s->model, "USB disk", sizeof s->model - 1);
    }

    if (wait_ready(s) != 0) {
        kprintf("[usbstor] %s never became ready (no medium?)\n", s->model);
        return -1;
    }

    uint8_t cap[8];
    memset(cap, 0, sizeof cap);
    uint8_t cdb_cap[10];
    memset(cdb_cap, 0, sizeof cdb_cap);
    cdb_cap[0] = SCSI_READ_CAPACITY10;
    if (bot_command(s, cdb_cap, 10, 1, cap, sizeof cap) != 0) {
        kprintf("[usbstor] %s did not answer READ CAPACITY\n", s->model);
        return -1;
    }
    uint32_t last = rd_be32(cap + 0);
    uint32_t bsz  = rd_be32(cap + 4);
    if (bsz == 0) bsz = BLK_SECTOR;
    if (bsz != BLK_SECTOR) {
        kprintf("[usbstor] %s has %u-byte blocks; only %u is supported\n",
                s->model, bsz, BLK_SECTOR);
        return -1;
    }
    s->block_size = bsz;
    s->blocks = (uint64_t)last + 1;

    s->name[0] = 'u'; s->name[1] = 's'; s->name[2] = 'b';
    s->name[3] = (char)('0' + g_count); s->name[4] = 0;

    blkdev_t b;
    memset(&b, 0, sizeof b);
    b.sectors     = s->blocks;
    b.sector_size = s->block_size;
    b.is_ssd      = 1;
    b.is_boot     = 0;
    b.drv         = s;
    b.read        = stor_read;
    b.write       = stor_write;
    b.flush       = 0;
    strncpy(b.name, s->name, sizeof b.name - 1);
    strncpy(b.model, s->model, sizeof b.model - 1);
    if (blk_register(&b) < 0) {
        kprintf("[usbstor] no room in the block table for %s\n", s->model);
        return -1;
    }

    g_count++;
    uint64_t mb = (s->blocks * s->block_size) / (1024 * 1024);
    kprintf("[ok] USB disk %s: %s, %lu MiB (%lu blocks%s)\n",
            s->name, s->model, (unsigned long)mb, (unsigned long)s->blocks,
            maxlun ? ", LUN 0 of several" : "");
    return 0;
}

int usbstor_count(void) { return g_count; }
const char *usbstor_name(int i) {
    return (i >= 0 && i < g_count) ? g_stor[i].name : "";
}

static const struct usb_id stor_ids[] = { { USB_ANY, USB_ANY, 8, 6, 0x50, 0 } };
const struct usb_driver usbstor_driver = { "usbstor", stor_ids, 1, stor_probe };

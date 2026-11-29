#include <stdint.h>
#include "acpi.h"
#include "mm.h"
#include "io.h"
#include "kprintf.h"
#include "string.h"

struct rsdp {
    char     signature[8];
    uint8_t  checksum;
    char     oem_id[6];
    uint8_t  revision;
    uint32_t rsdt_address;
    uint32_t length;
    uint64_t xsdt_address;
    uint8_t  ext_checksum;
    uint8_t  reserved[3];
} __attribute__((packed));

struct fadt {
    struct acpi_sdt_header h;
    uint32_t firmware_ctrl;
    uint32_t dsdt;
    uint8_t  reserved;
    uint8_t  preferred_pm_profile;
    uint16_t sci_int;
    uint32_t smi_cmd;
    uint8_t  acpi_enable;
    uint8_t  acpi_disable;
    uint8_t  s4bios_req;
    uint8_t  pstate_ctrl;
    uint32_t pm1a_evt_blk;
    uint32_t pm1b_evt_blk;
    uint32_t pm1a_cnt_blk;
    uint32_t pm1b_cnt_blk;
    uint32_t pm2_cnt_blk;
    uint32_t pm_tmr_blk;
    uint32_t gpe0_blk;
    uint32_t gpe1_blk;
    uint8_t  pm1_evt_len;
    uint8_t  pm1_cnt_len;
    uint8_t  pm2_cnt_len;
    uint8_t  pm_tmr_len;
    uint8_t  gpe0_blk_len;
    uint8_t  gpe1_blk_len;
    uint8_t  gpe1_base;
    uint8_t  cstate_ctrl;
    uint16_t worst_c2_latency;
    uint16_t worst_c3_latency;
    uint16_t flush_size;
    uint16_t flush_stride;
    uint8_t  duty_offset;
    uint8_t  duty_width;
    uint8_t  day_alarm;
    uint8_t  mon_alarm;
    uint8_t  century;
    uint16_t iapc_boot_arch;
    uint8_t  reserved2;
    uint32_t flags;
    struct acpi_gas reset_reg;
    uint8_t  reset_value;
    uint8_t  reserved3[3];
    uint64_t x_firmware_ctrl;
    uint64_t x_dsdt;
    struct acpi_gas x_pm1a_evt_blk;
    struct acpi_gas x_pm1b_evt_blk;
    struct acpi_gas x_pm1a_cnt_blk;
} __attribute__((packed));

struct facs {
    char     signature[4];
    uint32_t length;
    uint32_t hardware_signature;
    uint32_t firmware_waking_vector;
    uint32_t global_lock;
    uint32_t flags;
    uint64_t x_firmware_waking_vector;
    uint8_t  version;
    uint8_t  reserved[31];
} __attribute__((packed));

static struct acpi_info g_acpi;
static const struct fadt *g_fadt;

#define NSTATE 6
static struct { int valid; uint16_t a, b; } sstate[NSTATE];
static uint16_t pm1a_cnt_port, pm1b_cnt_port;
static const struct facs *g_facs;

static int sdt_checksum_ok(const struct acpi_sdt_header *h) {
    uint8_t sum = 0;
    const uint8_t *p = (const uint8_t *)h;
    for (uint32_t i = 0; i < h->length; i++) sum = (uint8_t)(sum + p[i]);
    return sum == 0;
}

static const struct rsdp *scan_rsdp(uint64_t phys_start, uint64_t phys_end) {
    for (uint64_t a = phys_start; a < phys_end; a += 16) {
        const struct rsdp *r = (const struct rsdp *)P2V(a);
        if (memcmp(r->signature, "RSD PTR ", 8) == 0) {
            uint8_t sum = 0;
            const uint8_t *p = (const uint8_t *)r;
            for (int i = 0; i < 20; i++) sum = (uint8_t)(sum + p[i]);
            if (sum == 0) return r;
        }
    }
    return 0;
}

static const struct rsdp *find_rsdp(void) {
    uint16_t ebda_seg = *(const uint16_t *)P2V(0x40E);
    uint64_t ebda = (uint64_t)ebda_seg << 4;
    const struct rsdp *r;
    if (ebda && (r = scan_rsdp(ebda, ebda + 1024))) return r;
    return scan_rsdp(0xE0000, 0x100000);
}

#define MAX_TABLES 32
static const struct acpi_sdt_header *g_tables[MAX_TABLES];
static int g_table_count;

const struct acpi_sdt_header *acpi_find(const char *sig) {
    for (int i = 0; i < g_table_count; i++)
        if (memcmp(g_tables[i]->signature, sig, 4) == 0) return g_tables[i];
    return 0;
}

static void cache_table(uint64_t phys) {
    if (g_table_count >= MAX_TABLES || !phys) return;
    const struct acpi_sdt_header *h = (const struct acpi_sdt_header *)P2V(phys);
    if (!sdt_checksum_ok(h)) return;
    g_tables[g_table_count++] = h;
}

int acpi_pm_profile(void) {
    return g_fadt ? (int)g_fadt->preferred_pm_profile : 0;
}

static void parse_sstates(const struct fadt *f) {
    uint64_t dsdt_phys = (f->h.length > 140 && f->x_dsdt) ? f->x_dsdt : (uint64_t)f->dsdt;
    if (!dsdt_phys) return;
    const struct acpi_sdt_header *d = (const struct acpi_sdt_header *)P2V(dsdt_phys);
    if (memcmp(d->signature, "DSDT", 4) != 0) return;
    const uint8_t *aml = (const uint8_t *)d + sizeof(*d);
    uint32_t len = d->length > sizeof(*d) ? d->length - sizeof(*d) : 0;

    for (uint32_t i = 0; i + 6 < len; i++) {
        if (aml[i] != '_' || aml[i+1] != 'S' || aml[i+3] != '_') continue;
        if (aml[i+2] < '0' || aml[i+2] > '5') continue;
        int n = aml[i+2] - '0';
        const uint8_t *p = aml + i + 4;
        if (*p != 0x12) continue;
        p++;
        uint8_t lead = *p;
        p += 1 + (lead >> 6);
        p++;
        int a = -1, b = -1;
        if (*p == 0x0A) { a = p[1]; p += 2; }
        else if (*p <= 0x09) { a = *p; p += 1; }
        if (*p == 0x0A) { b = p[1]; }
        else if (*p <= 0x09) { b = *p; }
        if (a < 0) continue;
        sstate[n].a = (uint16_t)(a << 10);
        sstate[n].b = (uint16_t)((b < 0 ? 0 : b) << 10);
        sstate[n].valid = 1;
    }
}

int acpi_sleep_type(int n, uint16_t *a, uint16_t *b) {
    if (n < 0 || n >= NSTATE || !sstate[n].valid) return 0;
    if (a) *a = sstate[n].a;
    if (b) *b = sstate[n].b;
    return 1;
}

void acpi_pm1_ports(uint16_t *a, uint16_t *b) {
    if (a) *a = pm1a_cnt_port;
    if (b) *b = pm1b_cnt_port;
}

int acpi_set_waking_vector(uint32_t phys) {
    if (!g_facs) return -1;
    struct facs *f = (struct facs *)(uintptr_t)g_facs;
    f->firmware_waking_vector = phys;
    if (f->length >= 32 && f->version >= 1) f->x_firmware_waking_vector = 0;
    return 0;
}

void acpi_init(void) {
    memset(&g_acpi, 0, sizeof(g_acpi));

    const struct rsdp *r = find_rsdp();
    if (!r) { kprintf("[acpi] no RSDP found\n"); return; }
    g_acpi.present  = 1;
    g_acpi.revision = r->revision;

    if (r->revision >= 2 && r->xsdt_address) {
        const struct acpi_sdt_header *xsdt =
            (const struct acpi_sdt_header *)P2V(r->xsdt_address);
        int n = (xsdt->length - sizeof(*xsdt)) / 8;
        const uint64_t *ent = (const uint64_t *)((const uint8_t *)xsdt + sizeof(*xsdt));
        for (int i = 0; i < n; i++) cache_table(ent[i]);
    } else {
        const struct acpi_sdt_header *rsdt =
            (const struct acpi_sdt_header *)P2V(r->rsdt_address);
        int n = (rsdt->length - sizeof(*rsdt)) / 4;
        const uint32_t *ent = (const uint32_t *)((const uint8_t *)rsdt + sizeof(*rsdt));
        for (int i = 0; i < n; i++) cache_table(ent[i]);
    }

    g_fadt = (const struct fadt *)acpi_find("FACP");
    if (g_fadt) {
        pm1a_cnt_port = (uint16_t)g_fadt->pm1a_cnt_blk;
        pm1b_cnt_port = (uint16_t)g_fadt->pm1b_cnt_blk;
        parse_sstates(g_fadt);

        uint64_t facs_phys = (g_fadt->h.length > 140 && g_fadt->x_firmware_ctrl)
                           ? g_fadt->x_firmware_ctrl : (uint64_t)g_fadt->firmware_ctrl;
        if (facs_phys) {
            const struct facs *fa = (const struct facs *)P2V(facs_phys);
            if (memcmp(fa->signature, "FACS", 4) == 0 && fa->length >= 24) g_facs = fa;
        }
    }

    const struct acpi_sdt_header *madt = acpi_find("APIC");
    if (madt) {
        const uint8_t *p = (const uint8_t *)madt + sizeof(*madt);
        g_acpi.lapic_addr = *(const uint32_t *)p;
        p += 8;
        const uint8_t *end = (const uint8_t *)madt + madt->length;
        while (p < end) {
            uint8_t type = p[0], reclen = p[1];
            if (reclen < 2) break;
            switch (type) {
            case 0:
                if ((p[4] & 1) && g_acpi.cpu_count < ACPI_MAX_CPUS)
                    g_acpi.cpu_lapic_id[g_acpi.cpu_count++] = p[3];
                break;
            case 1:
                if (g_acpi.ioapic_count < ACPI_MAX_IOAPIC) {
                    struct acpi_ioapic *io = &g_acpi.ioapic[g_acpi.ioapic_count++];
                    io->id       = p[2];
                    io->address  = *(const uint32_t *)(p + 4);
                    io->gsi_base = *(const uint32_t *)(p + 8);
                }
                break;
            case 2:
                if (g_acpi.iso_count < ACPI_MAX_ISO) {
                    struct acpi_iso *iso = &g_acpi.iso[g_acpi.iso_count++];
                    iso->bus    = p[2];
                    iso->source = p[3];
                    iso->gsi    = *(const uint32_t *)(p + 4);
                    iso->flags  = *(const uint16_t *)(p + 8);
                }
                break;
            case 5:
                g_acpi.lapic_addr = *(const uint64_t *)(p + 4);
                break;
            }
            p += reclen;
        }
    }

    const struct acpi_sdt_header *hpet = acpi_find("HPET");
    if (hpet) {
        const struct acpi_gas *gas = (const struct acpi_gas *)((const uint8_t *)hpet + 44);
        g_acpi.hpet_addr = gas->address;
        g_acpi.hpet_seq  = *((const uint8_t *)hpet + 52);
    }

    kprintf("[ok] ACPI rev %d: %d CPU(s), %d IOAPIC, lapic@0x%lx%s\n",
            g_acpi.revision, g_acpi.cpu_count, g_acpi.ioapic_count,
            g_acpi.lapic_addr, g_acpi.hpet_addr ? ", HPET" : "");
}

const struct acpi_info *acpi_get(void) { return &g_acpi; }

uint32_t acpi_irq_to_gsi(uint8_t irq, uint16_t *flags_out) {
    for (int i = 0; i < g_acpi.iso_count; i++)
        if (g_acpi.iso[i].source == irq) {
            if (flags_out) *flags_out = g_acpi.iso[i].flags;
            return g_acpi.iso[i].gsi;
        }
    if (flags_out) *flags_out = 0;
    return irq;
}

static void legacy_poweroff(void) {
    outw(0x604,  0x2000);
    outw(0xB004, 0x2000);
    outw(0x4004, 0x3400);
}

void acpi_poweroff(void) {
    cli();
    uint16_t a, b;
    if (acpi_sleep_type(5, &a, &b) && pm1a_cnt_port) {
        outw(pm1a_cnt_port, (uint16_t)(a | (1 << 13)));
        if (pm1b_cnt_port)
            outw(pm1b_cnt_port, (uint16_t)(b | (1 << 13)));
    }
    legacy_poweroff();
    for (;;) __asm__ volatile("cli; hlt");
}

void acpi_reboot(void) {
    cli();
    if (g_fadt && (g_fadt->flags & (1u << 10)) && g_fadt->reset_reg.address) {
        const struct acpi_gas *rr = &g_fadt->reset_reg;
        if (rr->address_space == 1)
            outb((uint16_t)rr->address, g_fadt->reset_value);
        else if (rr->address_space == 0)
            *(volatile uint8_t *)P2V(rr->address) = g_fadt->reset_value;
    }
    outb(0xCF9, 0x02);
    outb(0xCF9, 0x06);
    uint8_t good = 0x02;
    while (good & 0x02) good = inb(0x64);
    outb(0x64, 0xFE);
    struct { uint16_t limit; uint64_t base; } __attribute__((packed)) nidt = {0, 0};
    __asm__ volatile("lidt %0; int3" :: "m"(nidt));
    for (;;) __asm__ volatile("cli; hlt");
}

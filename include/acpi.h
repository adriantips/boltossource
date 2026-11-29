#pragma once
#include <stdint.h>

struct acpi_sdt_header {
    char     signature[4];
    uint32_t length;
    uint8_t  revision;
    uint8_t  checksum;
    char     oem_id[6];
    char     oem_table_id[8];
    uint32_t oem_revision;
    uint32_t creator_id;
    uint32_t creator_revision;
} __attribute__((packed));

int acpi_pm_profile(void);

struct acpi_gas {
    uint8_t  address_space;
    uint8_t  bit_width;
    uint8_t  bit_offset;
    uint8_t  access_size;
    uint64_t address;
} __attribute__((packed));

#define ACPI_MAX_CPUS    64
#define ACPI_MAX_IOAPIC  8
#define ACPI_MAX_ISO     32

struct acpi_ioapic {
    uint8_t  id;
    uint32_t address;
    uint32_t gsi_base;
};
struct acpi_iso {
    uint8_t  bus;
    uint8_t  source;
    uint32_t gsi;
    uint16_t flags;
};

struct acpi_info {
    int      present;
    int      revision;
    uint64_t lapic_addr;

    int      cpu_count;
    uint8_t  cpu_lapic_id[ACPI_MAX_CPUS];

    int      ioapic_count;
    struct acpi_ioapic ioapic[ACPI_MAX_IOAPIC];

    int      iso_count;
    struct acpi_iso iso[ACPI_MAX_ISO];

    uint64_t hpet_addr;
    uint8_t  hpet_seq;
};

void acpi_init(void);
const struct acpi_info *acpi_get(void);

const struct acpi_sdt_header *acpi_find(const char *sig);

void acpi_poweroff(void);

int  acpi_sleep_type(int n, uint16_t *slp_a, uint16_t *slp_b);
void acpi_pm1_ports(uint16_t *a, uint16_t *b);

int  acpi_set_waking_vector(uint32_t phys);
void acpi_reboot(void);

uint32_t acpi_irq_to_gsi(uint8_t irq, uint16_t *flags_out);

#pragma once
#include <stdint.h>

int  apic_init(void);
int  apic_active(void);
void lapic_eoi(void);
void lapic_enable_ap(void);
uint8_t lapic_id(void);

uint32_t ioapic_read_entry_lo(uint8_t irq);
uint32_t ioapic_read_entry_hi(uint8_t irq);
void ioapic_route_irq(uint8_t irq, uint8_t vector);
void ioapic_route_pci_irq(uint8_t irq, uint8_t vector);
void ioapic_mask_irq(uint8_t irq, int masked);

void lapic_send_init(uint8_t apic_id);
void lapic_send_sipi(uint8_t apic_id, uint8_t vector);
void lapic_send_ipi(uint8_t apic_id, uint8_t vector);
void lapic_broadcast_ipi(uint8_t vector);

void apic_msi_compose(uint8_t vector, uint32_t *addr_lo, uint32_t *data);

uint64_t lapic_timer_hz(void);

#pragma once
#include <stdint.h>

#define PTE_PRESENT 0x001ull
#define PTE_WRITE   0x002ull
#define PTE_USER    0x004ull
#define PTE_PWT     0x008ull
#define PTE_PCD     0x010ull
#define PTE_PS      0x080ull
#define PTE_NX      0x8000000000000000ull

void     vmm_init(void);
uint64_t vmm_kernel_pml4(void);
uint64_t vmm_current_pml4(void);
void     vmm_switch(uint64_t pml4_phys);

int      vmm_map(uint64_t pml4_phys, uint64_t virt, uint64_t phys, uint64_t flags);
int      vmm_unmap(uint64_t pml4_phys, uint64_t virt);
uint64_t vmm_get_phys(uint64_t pml4_phys, uint64_t virt);

uint64_t vmm_new_address_space(void);

void     vmm_free_address_space(uint64_t pml4_phys);

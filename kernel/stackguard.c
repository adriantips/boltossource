/* Stack canaries. Seeded from the TSC at boot; a mismatch panics. */
#include <stdint.h>
#include "kprintf.h"

uintptr_t __stack_chk_guard = (uintptr_t)0x595e9fbd94fda766ull;

/* Mix in some boot-time entropy so the canary is not a build-time constant. */
void stackguard_seed(void) {
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    uint64_t tsc = ((uint64_t)hi << 32) | lo;
    /* keep the low byte non-zero-terminated so string overruns still trip it */
    __stack_chk_guard ^= (tsc << 8) | 0x55;
}

__attribute__((noreturn))
void __stack_chk_fail(void) {
    kprintf("\n\n================ KERNEL PANIC ================\n");
    kprintf("  STACK SMASHING DETECTED\n");
    kprintf("  a buffer overflowed and corrupted a return frame\n");
    kprintf("  faulting return address: 0x%lx\n",
            (uint64_t)(uintptr_t)__builtin_return_address(0));
    kprintf("  System halted.\n");
    kprintf("=============================================\n");
    for (;;) __asm__ volatile("cli; hlt");
}

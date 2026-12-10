#include <stdint.h>
#include "io.h"
#include "kprintf.h"

uintptr_t __stack_chk_guard = (uintptr_t)0x595e9fbd94fda766ull;

void stackguard_seed(void) {
    uint64_t tsc = rdtsc();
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
    halt_forever();
}

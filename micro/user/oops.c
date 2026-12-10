// A service that misbehaves on request, to show what ring 3 is for: the kernel
// kills it, answers its callers with E_DIED, and starts a fresh one.
#include "lib.h"

int main(void) {
    int ex = AllocExch();
    RegisterSvc("OOPS", ex);
    for (;;) {
        msg_t m;
        if (WaitMsg(ex, &m) || TAG(m) != TAG_REQUEST) continue;
        switch (m.w[1]) {
        case 1: *(volatile int *)0 = 1; break;                          // null pointer
        case 2: outb(0x64, 0xFE); break;                                // reset the machine
        case 3: __asm__ volatile("cli"); break;                         // turn off interrupts
        case 4: (void)*(volatile uint64_t *)0xFFFFFFFF80100000ull; break;   // read the kernel
        }
        Respond(RQ_ID(m), 0, 0, 0);         // only reached if the kernel let it through
    }
}

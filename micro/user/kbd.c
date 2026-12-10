// The keyboard driver, in ring 3. IRQ 1 arrives as a message; ports 0x60 and
// 0x64 are the only ones the kernel lets it touch. Clients Request a key and
// get an answer when there is one, the way MMURTL's keyboard service worked.
#include "lib.h"

static const char plain[] =
    "\0\0331234567890-=\b\tqwertyuiop[]\n\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
static const char shifted[] =
    "\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\n\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";

static char keys[64];
static int khead, ktail, shift, ext;
static uint32_t waiting[8];
static int nwait;

static void scancode(uint8_t sc) {
    if (sc == 0xE0) { ext = 1; return; }
    int up = sc & 0x80, e = ext;
    ext = 0;
    sc &= 0x7F;
    if (sc == 0x2A || sc == 0x36) { shift = !up; return; }
    if (up || e || sc >= sizeof plain - 1) return;
    char c = shift ? shifted[sc] : plain[sc];
    if (c && ((khead + 1) & 63) != ktail) { keys[khead] = c; khead = (khead + 1) & 63; }
}

int main(void) {
    int ex = AllocExch();
    RegisterSvc("KEYBOARD", ex);
    while (inb(0x64) & 1) inb(0x60);        // whatever the BIOS left behind
    AttachIrq(1, ex);
    for (;;) {
        msg_t m;
        if (WaitMsg(ex, &m)) continue;
        if (TAG(m) == TAG_IRQ) {
            while (inb(0x64) & 1) scancode(inb(0x60));
            IrqDone(1);
        } else if (TAG(m) == TAG_REQUEST) {
            if (nwait < 8) waiting[nwait++] = RQ_ID(m);
            else Respond(RQ_ID(m), E_FULL, 0, 0);
        }
        while (nwait && khead != ktail) {
            Respond(waiting[0], 0, &keys[ktail], 1);
            ktail = (ktail + 1) & 63;
            memmove(waiting, waiting + 1, --nwait * sizeof waiting[0]);
        }
    }
}

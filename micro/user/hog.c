// Burns every spare cycle at priority 30 once asked to, so the shell can
// show that the real-time task doesn't notice.
#include "lib.h"

int main(void) {
    int ex = AllocExch();
    RegisterSvc("HOG", ex);
    int on = 0;
    uint64_t spins = 0;
    for (;;) {
        msg_t m;
        if (on) {
            if (++spins & 0xFFFFF) continue;
            if (CheckMsg(ex, &m)) continue;
        } else if (WaitMsg(ex, &m)) continue;
        if (TAG(m) != TAG_REQUEST) continue;
        if (m.w[1] <= 1) on = (int)m.w[1];
        Respond(RQ_ID(m), on, &spins, sizeof spins);
    }
}

// The real-time task: top priority, woken by a periodic alarm, measuring how
// long after the timer interrupt it actually ran.
#include "lib.h"

#define PERIOD 5

typedef struct { uint64_t n, avg_ns, worst_ns, best_ns, late, period_ms; } rtstat_t;

int main(void) {
    int ex = AllocExch();
    RegisterSvc("RT", ex);
    sysinfo_t si;
    Info(&si);
    uint64_t khz = si.tsc_hz / 1000 ? si.tsc_hz / 1000 : 1;
    uint64_t n = 0, sum = 0, worst = 0, best = ~0ull, late = 0;
    Alarm(ex, PERIOD, PERIOD);
    for (;;) {
        msg_t m;
        if (WaitMsg(ex, &m)) continue;
        uint64_t now = rdtsc();
        if (TAG(m) == TAG_ALARM) {
            uint64_t ns = (now - m.w[1]) * 1000000 / khz;
            n++; sum += ns;
            if (ns > worst) worst = ns;
            if (ns < best) best = ns;
            if (ns > PERIOD * 1000000ull) late++;
        } else if (TAG(m) == TAG_REQUEST) {
            if (m.w[1] == 0) {              // stats
                rtstat_t s = { n, n ? sum / n : 0, worst, n ? best : 0, late, PERIOD };
                Respond(RQ_ID(m), 0, &s, sizeof s);
            } else if (m.w[1] == 1) {       // reset
                n = sum = worst = late = 0; best = ~0ull;
                Respond(RQ_ID(m), 0, 0, 0);
            } else {                        // ping: measures the round trip
                Respond(RQ_ID(m), 0, 0, 0);
            }
        }
    }
}

// Between a Wi-Fi card and the part that knows how to be on a network (wifi.c).
#pragma once
#include "k.h"
enum { WQ_BK, WQ_BE, WQ_VI, WQ_VO, WQ_MGMT };
enum { WF_SAFE = 1, WF_AGG = 2, WF_RTS = 4 };        // SAFE: the slowest rate there is, for what has to arrive
// rates, the way everything here counts them: 0-3 are 1/2/5.5/11, 4-11 are 6 to 54, then MCS 0-15 from 12 and VHT 0-9 from 44
#define R_HT 12
#define R_VHT 44
struct wlpeer {
    u8 mac[6], ch, wide, side, sgi, slow;            // wide: 0/1/2 for 20/40/80 MHz. side: where the main 20 sits in that, Realtek's count
    u16 aid; u32 rates; u16 mcs, vht; u32 edca[4];   // rates: bits 0-11
    u8 density, prot, amp;                           // prot: old devices around, ask before talking fast. amp: how long a bundle they can take, 8 KB << amp
};
struct wl {
    const char *chip; u8 mac[6]; int wide, bad, mute; // widest it can do. bad: it needs a restart. mute: no interrupts, poll it
    int  (*start)(void); void (*stop)(void);         // may sleep, like everything here up to join
    int  (*chan)(int ch, int wide, int side, int quick); int (*tune)(void);
    void (*scan)(int on), (*aim)(const struct wlpeer *p), (*join)(const struct wlpeer *p), (*tick)(int dbm);   // join(0): left
    u8  *(*slot)(int q); void (*send)(int q, u32 n, int tid, int how);   // write a frame into slot(), then send() it. 0: full, ask again later
    void (*poll)(void); int (*tell)(char *b, int n); int (*rate)(void), (*warm)(void);   // warm: tune() again
    // only for cards that think for themselves
    int  (*hunt)(const char *name, int len, int on); // looks around on all channels by itself. name: just ask for this one, that's quicker. on: while connected
    int  (*ba)(int tid, int on, int ssn, int win);   // somebody's about to send us bundles. Called from inside poll()
    int  small, nobat, two, streams;                 // small: frames over 4 KB don't fit. nobat: it arranges its own bundles for sending. two: 2.4 GHz only. streams: 2 for two at a time
    int  away;                                       // on a stick, and the stick isn't in
};
extern struct wl *g_wl; extern int g_wlirq;
void wl_rx(const u8 *f, u32 n, int dbm, int rate);   // a whole frame, minus its checksum
void wl_acked(void);                                 // they answered something we sent, so they're still there
struct wl *rtw_find(void), *iwl_find(void), *ath_find(void), *rtwusb_find(void);
void wifi_new(struct wl *w);                         // a stick came or went

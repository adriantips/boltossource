// What Atheros burns into its AR9300 family, and the settings that come with each chip (athtab.c).
#pragma once
#include "k.h"
typedef int8_t s8; typedef int64_t s64;
struct athtab { const u32 *soc0, *soc2, *mac1, *mac2, *bb0, *bb1, *bb2, *rad1, *rad2, *ant2, *fast, *jp, *mixc, *mixp, *xlna, *rx[4], *tx[7]; };   // ..0 goes in first, ..1 second, ..2 last
struct athcal { u8 id; u16 n; const u8 *p; };
extern const struct athtab ath_9485, ath_9462, ath_9462b, ath_9565, ath_9580, ath_9380; extern const u8 ath_cal0[1088]; extern const struct athcal ath_cals[];
#define P_ __attribute__((packed))
struct athband { u32 com, com2; u16 ant[3]; u8 att[3], margin[3]; s8 slope, volt; u8 spur[5]; s8 nf[3]; u8 a[11]; s8 drop; u8 bias, b[3]; s8 gain; u8 c[2], endoff, d, frameon, e; u32 f[2]; u16 spdt; u8 lna, g[7]; } P_;
struct athpier { s8 ref; u8 volt, temp; s8 nfcal, nfpow; u8 rxtemp; } P_;
struct athee {       // powers count in half dB. A channel is one byte: 2300 + n, or 4800 + 5n
    u8 ver, tmpl, mac[6], cust[20]; u16 dom[2]; u8 chains, bands, misc, rfkill, bt, dev[2]; s8 off; u8 caps[2], can, conf, gpio[4], gains; u32 reg;
    struct athband b2; u8 div, x1[3]; s8 slopes[8], droplo, drophi;
    u8 pf2[3]; struct athpier p2[3][3]; u8 fcck[2], fleg2[3], f202[3], f402[3], cck[2][4], leg2[3][4], h202[3][14], h402[3][14], ci2[12], cf2[12][4], cp2[12][4];
    struct athband b5; s8 slopelo, slopehi; u8 attlo[3], marlo[3], atthi[3], marhi[3];
    u8 pf5[8]; struct athpier p5[3][8]; u8 fleg5[8], f205[8], f405[8], leg5[8][4], h205[8][14], h405[8][14], ci5[9], cf5[9][8], cp5[9][8];
} P_;
_Static_assert(sizeof(struct athee) == 1088, "a card's own data");

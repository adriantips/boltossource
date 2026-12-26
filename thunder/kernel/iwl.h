// How you talk to the firmware on an Intel Wi-Fi card. It counts bytes, so we count them too.
#pragma once
#define PK __attribute__((packed))
#define SIZE(s, n) _Static_assert(sizeof(struct s) == n, #s)

// what to ask for. The high byte is the department
enum {
    C_ALIVE = 1, C_ERROR = 2, C_INITDONE = 4, C_PHY = 8, C_SCANCFG = 0x10C, C_SCANREQ = 0x10D, C_SCANDONE = 0x0F, C_ADDSTA = 0x18, C_DELSTA = 0x19, C_TX = 0x1C, C_QUEUE = 0x1D, C_FLUSH = 0x1E, C_MAC = 0x28, C_TIME = 0x29,
    C_TIMENOTE = 0x2A, C_BIND = 0x2B, C_QUOTA = 0x2C, C_RATES = 0x4E, C_LSCAN = 0x51, C_PHYCFG = 0x6A, C_CALIB = 0x6B, C_PHYDB = 0x6C, C_LSCANDONE = 0x6D, C_POWER = 0x77, C_BACKOFF = 0x7E, C_NVM = 0x88, C_TXANT = 0x98, C_BT = 0x9B, C_MISSED = 0xA2,
    C_MACPOWER = 0xA9, C_SCANITER = 0xB5, C_RXPHY = 0xC0, C_RX = 0xC1, C_BA = 0xC5, C_COUNTRY = 0xC8, C_MCAST = 0xD0, C_SMART = 0xD1, C_BEACONS = 0xD2, C_LSCANITER = 0xE7, C_LTR = 0xEE, C_PAGES = 0x14F,
    C_SOC = 0x201, C_EXTCFG = 0x203, C_PROTECT = 0x305, C_NMAC = 0x308, C_NLINK = 0x309, C_NSTA = 0x30A, C_NSTADEL = 0x30C, C_PROTNOTE = 0x3FB, C_HEAT = 0x404, C_TOOHOT = 0x4FE, C_DQA = 0x500, C_RLC = 0x508, C_TLC = 0x50F, C_BAID = 0x516, C_NQUEUE = 0x517, C_TLCNOTE = 0x5F7,
    C_NVMDONE = 0xC00, C_NVMINFO = 0xC02, C_PNVMDONE = 0xCFE,
};
enum { ADD = 1, MOD, DEL };
// things a firmware file says about itself
enum { A_DWELL = 32, A_QUOTA = 38, A_DWELL2 = 42, A_NVM = 48, A_SCANCFG = 56, A_CHANVER = 58, A_SMART = 68, A_COUNTRY = 9, A_STA = 30 };
enum { F_LAR = 1, F_USCAN = 2, F_DS = 9, F_DQA = 12, F_COUNTRIES = 29, F_PIECES = 32, F_SOC = 37, F_CDB = 39, F_NOQUOTA = 44, F_UHB = 48, F_PROTECT = 54, F_BAID = 63, F_HEAT = 74, F_MLD = 110 };

struct PK m_ac { u16 min, max; u8 aifsn, fifos; u16 txop; };
struct PK m_mac { u32 id, action, type, tsf; u8 me[6]; u16 r0; u8 ap[6]; u16 r1; u32 cck, ofdm, protect, preamble, slot, filter, qos; struct m_ac ac[5]; u32 assoc, dtim_at; u64 dtim_tsf; u32 bi, bi_inv, dtim, dtim_inv, listen, aid, heard, pad; };
SIZE(m_mac, 148);
struct PK m_phy { u32 id, action, when, color; u8 band, ch, width, pos; u32 tx, rx, acq, dsp; }; SIZE(m_phy, 36);
struct PK m_phyu { u32 id, action, when, color, ch; u8 band, width, pos, r; u32 tx, rx, acq, dsp; }; SIZE(m_phyu, 40);
struct PK m_phyn { u32 id, action, ch; u8 band, width, pos, r; u32 lmac, rx, dsp, r1; }; SIZE(m_phyn, 32);
struct PK m_bind { u32 id, action, mac[3], phy, lmac; }; SIZE(m_bind, 28);
struct PK m_sta { u8 mod, awake; u16 notx; u32 mac; u8 addr[6]; u16 r0; u8 sta, what; u16 r1; u32 flags, mask; u8 addba, delba; u16 ssn, sleep; u8 state, type; u16 aid, beam; u32 queues; u16 win; u8 sp, uapsd; }; SIZE(m_sta, 48);
struct PK m_time { u32 mac, action, id, when, delay, after, every, len; u8 times, frags; u16 how; }; SIZE(m_time, 36);
struct PK m_smart { u32 state, mark[2], slow[5][2], fast[5][2]; }; SIZE(m_smart, 92);
struct PK m_rates { u8 sta, r0; u16 control; u8 flags, delim, one, two, first[4]; u16 time; u8 start, most; u32 r1, t[16], bf; }; SIZE(m_rates, 88);
struct PK m_txq { u8 token, sta, tid, q, on, agg, fifo, win; u16 ssn, r; }; SIZE(m_txq, 12);
struct PK m_macpow { u32 id; u16 flags, alive; u32 t[4]; u8 r[16]; }; SIZE(m_macpow, 40);
struct PK m_mcast { u8 own, port, n, all, ap[6], r[2]; }; SIZE(m_mcast, 12);
struct PK m_country { u16 cc; u8 from, r; u32 key, r1[5]; }; SIZE(m_country, 28);
struct PK m_pages { u32 flags, size, n, at[33]; }; SIZE(m_pages, 144);
struct PK m_tx { u16 len, off; u32 flags; u8 tries, bt; u16 r0; u32 rate; u8 sta, sec, first, r1, key[16]; u32 r2, life, back; u8 backhi, rts, data, tid; u16 pm, r3; }; SIZE(m_tx, 56);
struct PK m_tx2 { u16 len, off; u32 flags; u8 dram[8]; u32 rate; }; SIZE(m_tx2, 20);
struct PK m_tx3 { u16 len, flags; u32 off; u8 dram[8]; u32 rate; u8 r[8]; }; SIZE(m_tx3, 28);

// looking around. Three ways of asking, depending on how old the card is
struct PK m_probe { u16 hdr[2], band[3][2], all[2]; u8 b[512]; }; SIZE(m_probe, 532);
struct PK m_probe1 { u16 hdr[2], band[2][2], all[2]; u8 b[512]; }; SIZE(m_probe1, 528);
struct PK m_ssid { u8 id, n, s[32]; };
struct PK m_lscan {
    u32 r0; u8 n, active, passive, frag, slow, r1; u16 rxchain; u32 flags, out, pause, band, filter; struct { u32 flags, rate; u8 sta, r[3]; } tx[2];
    struct m_ssid ssid[20]; u32 prio, iters, delay; struct { u16 delay; u8 n, full; } plan[2]; struct { u16 flags; u8 full, r; } opt[2]; u8 rest[];
}; SIZE(m_lscan, 764);
struct PK m_lchan { u32 flags; u16 ch, n; u32 gap; }; SIZE(m_lchan, 12);
struct PK m_uchan { u32 flags; u8 ch, n; u16 gap; }; SIZE(m_uchan, 8);
struct PK m_scancfg { u32 flags, tx, rx, rates, out, pause; u8 active, passive, frag, slow, me[6], sta, chflags; }; SIZE(m_scancfg, 36);
struct PK m_uscan7 { u32 r0, uid, ooc; u16 flags; u8 r2, mac, active, passive, frag, aps, social, r; u16 budget; u32 out[2], pause[2], prio; u8 chflags, n; u16 r1; }; SIZE(m_uscan7, 48);
struct PK m_uscan8 { u32 r0, uid, ooc; u16 flags; u8 r2, mac, active[2], r, aps, social, flags2; u16 budget; u32 out[2], pause[2], prio; u8 passive[2], frags[2], chflags, n; u16 r1; }; SIZE(m_uscan8, 52);
struct PK m_tail { struct { u16 gap; u8 n, r; } plan[2]; u16 delay, r; struct m_probe1 p; struct m_ssid ssid[20]; }; SIZE(m_tail, 1220);
struct PK m_scan {      // 14 and 17 have the same shape
    u32 uid, ooc; u16 flags; u8 r0, mac, active[2], ad2, ad5, social, flags2; u16 budget; u32 out[2], pause[2], prio; u8 passive[2], frags[2];
    u8 chflags, n, aps[2]; struct { u32 flags; u8 ch, a, b, c; } c[67]; struct { u16 gap; u8 n, r; } plan[2]; u16 delay, r1; struct m_probe p; u8 nshort, nap; u16 r2; struct m_ssid ssid[20]; u32 shorts[8]; u8 ap[16][6];
}; SIZE(m_scan, 1940);

// newer cards only
struct PK m_nqueue { u32 op, sta; u8 tid, r[3]; u32 flags, size; u64 bytes, ring; }; SIZE(m_nqueue, 36);
struct PK m_tlc { u8 sta, r[3], width, mode, chains, sgi; u16 flags, old, ht[2][3], most, txop; }; SIZE(m_tlc, 28);
struct PK m_rlc { u32 phy, rx, r0, sad[4]; u8 flags, r1[3]; }; SIZE(m_rlc, 32);
struct PK m_protect { u32 id, action, conf, len, times, every; }; SIZE(m_protect, 24);
struct PK m_baid { u32 action, sta; u8 tid, r[3]; u16 ssn, win; }; SIZE(m_baid, 16);
struct PK m_nmac { u32 id, action, type; u8 me[6]; u16 r0; u32 filter; u16 he, heap; u32 eht, noack; u8 assoc, esr; u16 sync, aid, r1, policy, r2; u32 ct; }; SIZE(m_nmac, 52);
struct PK m_nlink {
    u32 action, link, mac, phy; u8 me[6]; u16 r0; u32 what, on, lmac, cck, ofdm, preamble, slot, protect, qos; struct m_ac ac[5]; u8 he[4]; u16 trig[4][4];
    u32 bi, dtim; u16 punct, rts; u32 flags, mask; u8 ref[6]; u16 r1; u8 ix, color, spec, r2, ibss[6]; u16 r3; u32 r4[8];
}; SIZE(m_nlink, 208);
struct PK m_nsta { u32 sta, link; u8 mld[6]; u16 r0; u8 addr[6]; u16 r1; u32 type, aid, beam, mfp, mimo, mimoprot, ack, rnd, gap, size; u32 ext[5]; u32 sp, uapsd, htc; }; SIZE(m_nsta, 96);

// what it reads before it wakes up
struct PK m_ctx { u16 mac, ver, size, r0; u32 flags, r1; u64 r2, rfree, rused, rstat, cmdq; u8 cmdn, r3[7]; u32 r4[4]; u64 dump; u32 dumpn, r5; u64 dbg; u32 dbgn, r6; u64 pnvm; u32 pnvmn, r7, r8[16]; u64 umac[64], lmac[64], virt[64]; u32 r9[16]; }; SIZE(m_ctx, 1792);
struct PK m_ctx3 { u16 ver, size; u32 config; u64 info, crhead, trtail, crtail, trhead; u16 crn, trn; u64 mtr, mcr; u16 mtrn, mcrn, vec[4]; u8 v[4]; u16 flags, msi; u64 scratch; u32 scratchn, r; }; SIZE(m_ctx3, 104);
struct PK m_scratch { u16 mac, ver, size, r0; u32 flags, r1; u64 pnvm; u32 pnvmn, r2; u64 hwm; u32 hwmn, r3; u64 rfree; u32 r4; u64 power; u32 powern, r5, r6[12]; u64 umac[64], lmac[64], virt[64]; }; SIZE(m_scratch, 1660);

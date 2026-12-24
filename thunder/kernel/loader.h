// What our own loaders leave behind for the kernel. boot_drive in the bootinfo points at it.
#pragma once
#include <stdint.h>
struct bootext { uint32_t magic, rgb; uint64_t rsdp; char cmd[480]; uint64_t rtmark, rt; };        // rt: where the firmware keeps the few services it still offers later
struct bootscr { uint64_t fb; uint32_t pitch, rgb; uint16_t w, h, mw, mh; };                       // a picture, and the size its monitor asked for (0: it didn't say)
struct bootgop { uint64_t fb; uint16_t modes, w, h, topw, toph; uint8_t fmt, edid; uint32_t spare; };    // everything the firmware can draw on: the size it's in, and the biggest it knows
struct bootmore { uint32_t magic, n; uint64_t t0, t1; uint16_t wh[64][2]; uint32_t scrs, gops, said, spare; struct bootscr scr[4]; uint8_t edid[2][128]; struct bootgop all[8]; uint32_t csm, tables; uint64_t smbios, smbios3; };      // when the loader began and ended, the sizes this screen can do, and every screen it found
#define EXT_MAGIC  0x54484E44u
#define MORE_MAGIC 0x45524F4Du
#define RT_MARK    0x5245535245484E54ull
_Static_assert(sizeof(struct bootext) == 512, "bootmore comes right behind it");
#ifdef __ELF__
extern struct bootmore g_more;
#endif

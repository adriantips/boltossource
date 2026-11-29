/* BoltBoot: Mini's own firmware for the Zero3, to replace U-Boot and TF-A someday.
 * boot0 runs in SRAM and brings up clocks, power and DRAM. boot1 isn't written yet. */
#pragma once

#define SRAM_BASE          0x00020000
#define FEL_HOLE           0x00021000      /* ..0x21FFF: never written by boot0 */
#define BOOT0_ENTRY64      0x00022000
#define BOOT0_MAX          0x0000C000      /* what the ROM loads: 48 KiB at most */
#define BOOT0_REPORT       0x00050000
#define BOOT0_REPORT_SIZE  0x00001000
#define BOOT0_STACK_TOP    0x00052A00

/* In the 32-bit blob at 0x20000 (start32.S lays these out with .org). */
#define HDR_FLAGS          0x018           /* set by pi.py fel: 1 = return to FEL */
#define HDR_BOOT_MEDIA     0x028           /* written by the ROM on a card boot   */
#define OFF_START32        0x060
#define OFF_BACK_IN_32     0x400
#define OFF_FEL_STASH      0x800           /* sp, lr, cpsr, sctlr, vbar, sp_irq   */

#define BOOT_FLAG_FEL      1u

/* The H616/H618's writable copy of RVBAR, at one of two places depending on
 * the die (SRAM_VER_REG[7:0]), and the "CPU hotplug" mailbox the ROM checks
 * after a warm reset: the magic, then where to jump in AArch32. */
#define SRAM_VER_REG       0x03000024
#define RVBAR_A            0x09010040
#define RVBAR_B            0x08100040
#define R_CPUCFG           0x07000400
#define HOTPLUG_FLAG       (R_CPUCFG + 0x1C0)
#define HOTPLUG_ENTRY      (R_CPUCFG + 0x1C4)
#define HOTPLUG_MAGIC      0xFA50392F

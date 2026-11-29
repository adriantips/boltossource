#pragma once

#define SRAM_BASE          0x00020000
#define FEL_HOLE           0x00021000
#define BOOT0_ENTRY64      0x00022000
#define BOOT0_MAX          0x0000C000
#define BOOT0_REPORT       0x00050000
#define BOOT0_REPORT_SIZE  0x00001000
#define BOOT0_STACK_TOP    0x00052A00

#define HDR_FLAGS          0x018
#define HDR_BOOT_MEDIA     0x028
#define OFF_START32        0x060
#define OFF_BACK_IN_32     0x400
#define OFF_FEL_STASH      0x800

#define BOOT_FLAG_FEL      1u

#define SRAM_VER_REG       0x03000024
#define RVBAR_A            0x09010040
#define RVBAR_B            0x08100040
#define R_CPUCFG           0x07000400
#define HOTPLUG_FLAG       (R_CPUCFG + 0x1C0)
#define HOTPLUG_ENTRY      (R_CPUCFG + 0x1C4)
#define HOTPLUG_MAGIC      0xFA50392F

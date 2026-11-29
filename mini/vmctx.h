#pragma once

#define CTX_X          0
#define CTX_PC         31
#define CTX_PSTATE     32
#define CTX_SP_EL0     33
#define CTX_SP_EL1     34
#define CTX_ELR_EL1    35
#define CTX_SPSR_EL1   36
#define CTX_SYS        37
#define NSYS           20
#define CTX_FPSR       57
#define CTX_FPCR       58
#define CTX_ESR        59
#define CTX_FAR        60
#define CTX_HPFAR      61
#define CTX_KIND       62
#define CTX_HCR        63
#define CTX_VTTBR      64
#define CTX_VTCR       65
#define CTX_VMPIDR     66
#define CTX_CNTHCTL    67
#define CTX_HX         68
#define CTX_H_SP_EL0   81
#define CTX_H_SP_EL1   82
#define CTX_H_ELR_EL1  83
#define CTX_H_SPSR_EL1 84
#define CTX_H_ELR2     85
#define CTX_H_SPSR2    86
#define CTX_H_FPSR     87
#define CTX_H_FPCR     88
#define CTX_H_SYS      89
#define CTX_Q          110
#define CTX_HQ         174
#define CTX_WORDS      238

#define HYP_PING       0x4B560000
#define HYP_RUN        0x4B560001
#define HYP_TLBI       0x4B560002
#define HYP_INIT       0x4B560003

#define EXIT_SYNC      0
#define EXIT_IRQ       1
#define EXIT_FIQ       2
#define EXIT_SERROR    3

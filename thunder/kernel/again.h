#pragma once
#define LOGSZ (1u << 17)
struct bootinfo; extern char *g_log; extern u64 *g_logn, g_keepat, g_keepsz;
void again_init(struct bootinfo *b), again_bye(void), dog(void), waited(u64 *t, u64 *sum), nmi(struct registers *r); int again_ok(void); void lapic_nmi(u8 id); u32 raw_rdmsr(u32 msr, u64 *v), raw_wrmsr(u32 msr, u64 v); NORETURN void die(const char *why, struct registers *r);

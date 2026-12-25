#pragma once
#define MOD_BASE 0xFFFFFFFFC0000000ull
#define MOD_MOST (256ull << 20)
struct modhead { char magic[8]; unsigned long long mark; int (*start)(void); char name[40]; };      // the first thing in the file. mark: a fingerprint of the kernel it was linked with

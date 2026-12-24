#pragma once
int look(const u8 *img, u64 blocks, char *out, int dirty); const u8 *look_ino(u32 n); u32 look_map(const u8 *r, u64 x); u64 look_size(const u8 *r);
int look_dir(u32 n, int (*fn)(void *, const char *, int, u32, u32), void *arg);

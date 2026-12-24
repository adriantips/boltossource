// pack IN OUT [LEVEL]: squeeze a disk image into 64 KB LZ4 chunks the kernel can read one at a time. Empty chunks cost nothing.
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "lz4/lz4hc.h"
#define CH 65536
static int in, lvl = 11; static uint64_t n; static struct { char *p; int z; } *c; static _Atomic uint64_t at;
static void *go(void *a) {
    (void)a; char *b = malloc(CH), *o = malloc(LZ4_compressBound(CH)); static const char zero[CH]; uint64_t i;
    while ((i = at++) < n) { ssize_t r = pread(in, b, CH, (off_t)(i * CH)); if (r < CH) memset(b + (r > 0 ? r : 0), 0, (size_t)(CH - (r > 0 ? r : 0))); if (!memcmp(b, zero, CH)) continue; int z = LZ4_compress_HC(b, o, CH, LZ4_compressBound(CH), lvl); if (z <= 0 || z > CH - 4096) { z = CH; c[i].p = malloc(CH); memcpy(c[i].p, b, CH); } else { c[i].p = malloc((size_t)z); memcpy(c[i].p, o, (size_t)z); } c[i].z = z; }
    return 0;
}
int main(int k, char **v) {
    if (k < 3) return 2; if (k > 3) lvl = atoi(v[3]); in = open(v[1], O_RDONLY); struct stat s; if (in < 0 || fstat(in, &s)) { perror(v[1]); return 1; } n = ((uint64_t)s.st_size + CH - 1) / CH; c = calloc(n, sizeof *c); pthread_t t[16]; int nt = (int)sysconf(_SC_NPROCESSORS_ONLN); if (nt > 16) nt = 16; for (int i = 0; i < nt; i++) pthread_create(&t[i], 0, go, 0); for (int i = 0; i < nt; i++) pthread_join(t[i], 0);
    struct { char m[8]; uint64_t size; uint32_t ch, pad; uint64_t n; uint8_t r[32]; } h = { "THUNLIVE", n * CH, CH, 0, n, { 0 } }; uint64_t *o = calloc(n + 1, 8), p = 64 + (n + 1) * 8; for (uint64_t i = 0; i < n; i++) { o[i] = p; p += (uint64_t)c[i].z; } o[n] = p;
    FILE *f = fopen(v[2], "wb"); if (!f) { perror(v[2]); return 1; } fwrite(&h, 64, 1, f); fwrite(o, 8, n + 1, f); for (uint64_t i = 0; i < n; i++) if (c[i].z) fwrite(c[i].p, 1, (size_t)c[i].z, f); if (fclose(f)) { perror(v[2]); return 1; } printf("live image: %llu MB of system in %llu MB\n", (unsigned long long)(n >> 4), (unsigned long long)(p >> 20)); return 0;
}

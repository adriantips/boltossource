#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <assert.h>
#include <math.h>

void *kmalloc(uint64_t n) { return malloc((size_t)n); }
void kfree(void *p) { free(p); }

#include "../../kernel/mp3.c"

#include "../../include/sound.h"
#include "../../include/vfs.h"

file *vfs_open(const char *path, int flags) {
    (void)flags;
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0;
    file *f = (file *)calloc(1, sizeof *f);
    f->priv = fp;
    return f;
}
int64_t vfs_read(file *f, void *buf, uint64_t len) {
    return (int64_t)fread(buf, 1, (size_t)len, (FILE *)f->priv);
}
int64_t vfs_write(file *f, const void *buf, uint64_t len) {
    return (int64_t)fwrite(buf, 1, (size_t)len, (FILE *)f->priv);
}
int64_t vfs_lseek(file *f, int64_t off, int whence) {
    FILE *fp = (FILE *)f->priv;
    fseek(fp, (long)off, whence == SEEK_END ? SEEK_END
                       : whence == SEEK_CUR ? SEEK_CUR : SEEK_SET);
    return ftell(fp);
}
void vfs_close(file *f) { fclose((FILE *)f->priv); free(f); }


static int fails;

static void check(int ok, const char *what) {
    if (!ok) { printf("  FAIL %s\n", what); fails++; }
}

static void selftest_huffman(void) {
    int symbols = 0;
    for (int t = 0; t < 34; t++) {
        if (!htab[t].n) continue;
        for (int s = 0; s < htab[t].n; s++) {
            uint8_t bytes[4] = { 0, 0, 0, 0 };
            int len = htab[t].len[s];
            uint32_t code = htab[t].cod[s];
            for (int b = 0; b < len; b++)
                if ((code >> (len - 1 - b)) & 1) bytes[b >> 3] |= (uint8_t)(0x80u >> (b & 7));
            br_t br;
            br_init(&br, bytes, sizeof bytes);
            int got = huff_sym(&br, root[t]);
            if (got != s || (int)br.bit != len) {
                printf("  FAIL table %d symbol %d decoded as %d in %u bits (want %d in %d)\n",
                       t, s, got, br.bit, s, len);
                fails++;
                return;
            }
            symbols++;
        }
    }
    printf("  ok: %d Huffman codewords round-trip through their trees\n", symbols);
}

static void selftest_window(void) {
    static const double row0[16] = {
         0.000000000, -0.000442505,  0.003250122, -0.007003784,
         0.031082153, -0.078628540,  0.100311279, -0.572036743,
         1.144989014,  0.572036743,  0.100311279,  0.078628540,
         0.031082153,  0.007003784,  0.003250122,  0.000442505
    };
    static const double row1[16] = {
        -0.000015259, -0.000473022,  0.003326416, -0.007919312,
         0.030517578, -0.084182739,  0.090927124, -0.600219727,
         1.144287109,  0.543823242,  0.108856201,  0.073059082,
         0.031478882,  0.006118774,  0.003173828,  0.000396729
    };
    for (int c = 0; c < 16; c++) {
        check(fabs(dwin[32 * c + 0] - row0[c]) < 1e-9, "synthesis window row 0");
        check(fabs(dwin[32 * c + 1] - row1[c]) < 1e-9, "synthesis window row 1");
    }
    if (!fails) printf("  ok: the synthesis window matches Table B.3 rows 0 and 1\n");
}

static void selftest_window_energy(void) {
    double s = 0;
    for (int i = 0; i < 512; i++) s += (double)dwin[i] * dwin[i];
    check(fabs(s - 64.0) < 1e-3, "the synthesis window's squares sum to 64");
    if (!fails) printf("  ok: the window is normalised (sum of squares %.4f)\n", s);
}

static void selftest_sniff(void) {
    uint8_t wav[256];
    memset(wav, 0, sizeof wav);
    memcpy(wav, "RIFF", 4);
    memcpy(wav + 8, "WAVEfmt ", 8);
    check(!mp3_sniff(wav, sizeof wav), "a WAV must not sniff as an MP3");

    uint8_t junk[4096];
    for (size_t i = 0; i < sizeof junk; i++) junk[i] = (uint8_t)(i * 37u);
    check(!mp3_sniff(junk, sizeof junk), "sawtooth bytes must not sniff as an MP3");

    uint8_t tag[512];
    memset(tag, 0, sizeof tag);
    memcpy(tag, "ID3", 3);
    check(mp3_sniff(tag, sizeof tag), "an ID3 tag is an MP3");
    if (!fails) printf("  ok: sniffing tells MP3 from not-MP3\n");
}

static void selftest_damage(const uint8_t *file, uint32_t len) {
    int16_t pcm[4096];
    for (uint32_t cut = 1; cut < len; cut += (len / 40) + 1) {
        const char *err;
        mp3_t *m = mp3_open(file, cut, &err);
        if (!m) continue;
        for (int i = 0; i < 12; i++) if (!mp3_read(m, pcm, 1024)) break;
        mp3_close(m);
    }
    unsigned seed = 12345;
    uint8_t *copy = (uint8_t *)malloc(len);
    for (int round = 0; round < 300; round++) {
        memcpy(copy, file, len);
        for (int k = 0; k < 8; k++) {
            seed = seed * 1103515245u + 12345u;
            copy[(seed >> 8) % len] ^= (uint8_t)(seed >> 20);
        }
        const char *err;
        mp3_t *m = mp3_open(copy, len, &err);
        if (!m) continue;
        for (int i = 0; i < 12; i++) if (!mp3_read(m, pcm, 1024)) break;
        mp3_close(m);
    }
    free(copy);
    printf("  ok: truncated and corrupted files decode or are refused, never crash\n");
}

static uint8_t *slurp(const char *path, uint32_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); exit(2); }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = (uint8_t *)malloc((size_t)n);
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) { fprintf(stderr, "short read\n"); exit(2); }
    fclose(f);
    *len = (uint32_t)n;
    return buf;
}

static int dump_native(const char *in, const char *out) {
    uint32_t len;
    uint8_t *file = slurp(in, &len);
    const char *err = "?";
    mp3_t *m = mp3_open(file, len, &err);
    if (!m) { fprintf(stderr, "mp3_open: %s\n", err); return 2; }

    FILE *o = fopen(out, "wb");
    if (!o) { fprintf(stderr, "cannot write %s\n", out); return 2; }
    fprintf(stderr, "%s | %u frames | %u ms\n",
            mp3_describe(m), m->nframes, mp3_duration_ms(m));

    uint32_t total = 0;
    while (!m->ended) {
        uint32_t n = decode_frame(m);
        if (!n) break;
        fwrite(m->nat + 2, sizeof(int16_t), (size_t)n * 2, o);
        total += n;
    }
    fclose(o);
    fprintf(stderr, "decoded %u frames at %u Hz\n", total, mp3_rate(m));
    mp3_close(m);
    free(file);
    return 0;
}

static int dump_48k(const char *in, const char *out) {
    uint32_t len;
    uint8_t *file = slurp(in, &len);
    const char *err = "?";
    mp3_t *m = mp3_open(file, len, &err);
    if (!m) { fprintf(stderr, "mp3_open: %s\n", err); return 2; }
    FILE *o = fopen(out, "wb");
    int16_t pcm[4096];
    for (;;) {
        uint32_t n = mp3_read(m, pcm, 2048);
        if (!n) break;
        fwrite(pcm, sizeof(int16_t), (size_t)n * 2, o);
    }
    fclose(o);
    mp3_close(m);
    free(file);
    return 0;
}

static int dump_seek(const char *in, uint32_t ms, const char *out) {
    uint32_t len;
    uint8_t *file = slurp(in, &len);
    const char *err = "?";
    mp3_t *m = mp3_open(file, len, &err);
    if (!m) { fprintf(stderr, "mp3_open: %s\n", err); return 2; }

    mp3_seek_ms(m, ms);
    FILE *o = fopen(out, "wb");
    int16_t pcm[4096];
    uint32_t made = 0;
    while (made < 48000u * 2) {
        uint32_t n = mp3_read(m, pcm, 2048);
        if (!n) break;
        fwrite(pcm, sizeof(int16_t), (size_t)n * 2, o);
        made += n;
    }
    fclose(o);
    fprintf(stderr, "asked for %u ms, decoder reports %u ms, %u frames\n",
            ms, mp3_position_ms(m) - made * 1000 / 48000, made);
    mp3_close(m);
    free(file);
    return 0;
}

int main(int argc, char **argv) {
    if (argc >= 2 && strcmp(argv[1], "--selftest") == 0) {
        build_tables();
        selftest_huffman();
        selftest_window();
        selftest_window_energy();
        selftest_sniff();
        if (argc >= 3) {
            uint32_t len;
            uint8_t *f = slurp(argv[2], &len);
            selftest_damage(f, len);
            free(f);
        }
        if (fails) { printf("%d failure(s)\n", fails); return 1; }
        printf("host mp3: ok\n");
        return 0;
    }
    if (argc == 4 && strcmp(argv[1], "--native") == 0) return dump_native(argv[2], argv[3]);
    if (argc == 4 && strcmp(argv[1], "--48k") == 0)    return dump_48k(argv[2], argv[3]);
    if (argc == 3 && strcmp(argv[1], "--which") == 0) {
        snd_t s;
        const char *err = "?";
        if (snd_open(argv[2], &s, &err) != 0) { printf("refused: %s\n", err); return 1; }
        printf("%s | %s\n", s.kind == SND_MP3 ? "MP3" : "WAV", snd_describe(&s));
        snd_close(&s);
        return 0;
    }
    if (argc == 5 && strcmp(argv[1], "--seek") == 0)
        return dump_seek(argv[3], (uint32_t)atoi(argv[2]), argv[4]);

    fprintf(stderr, "usage: mp3-host --selftest [FILE.mp3]\n"
                    "       mp3-host --native FILE.mp3 OUT.pcm\n"
                    "       mp3-host --48k    FILE.mp3 OUT.pcm\n"
                    "       mp3-host --seek MS FILE.mp3 OUT.pcm\n");
    return 2;
}

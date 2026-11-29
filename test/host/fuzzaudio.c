#include <math.h>
#include "fuzz.h"
#include "vfs.h"
#include "wav.h"
#include "sound.h"

static const uint8_t *vfile;
static uint32_t       vfile_len;

typedef struct { uint32_t pos; } vhandle;

file *vfs_open(const char *path, int flags) {
    (void)path; (void)flags;
    if (!vfile) return 0;
    file *f = (file *)calloc(1, sizeof *f);
    if (!f) return 0;
    vhandle *h = (vhandle *)calloc(1, sizeof *h);
    if (!h) { free(f); return 0; }
    f->priv = h;
    return f;
}

int64_t vfs_read(file *f, void *buf, uint64_t len) {
    vhandle *h = (vhandle *)f->priv;
    if (h->pos >= vfile_len) return 0;
    uint64_t left = vfile_len - h->pos;
    if (len > left) len = left;
    if (len > 1 && (h->pos & 1)) len /= 2;
    memcpy(buf, vfile + h->pos, (size_t)len);
    h->pos += (uint32_t)len;
    return (int64_t)len;
}

int64_t vfs_write(file *f, const void *buf, uint64_t len) {
    (void)f; (void)buf;
    return (int64_t)len;
}

int64_t vfs_lseek(file *f, int64_t off, int whence) {
    vhandle *h = (vhandle *)f->priv;
    int64_t at = whence == SEEK_END ? (int64_t)vfile_len + off
               : whence == SEEK_CUR ? (int64_t)h->pos + off : off;
    if (at < 0) at = 0;
    if (at > (int64_t)vfile_len) at = (int64_t)vfile_len;
    h->pos = (uint32_t)at;
    return at;
}

void vfs_close(file *f) { if (f) { free(f->priv); free(f); } }

#include "../../kernel/mp3.c"

#define MAXSEED (1u << 17)

static fz_seed mp3_seeds[8];
static int     n_mp3_seeds;
static fz_seed wav_seeds[4];
static int     n_wav_seeds;
static fz_seed any_seeds[12];
static int     n_any_seeds;

static int load_seed(const char *path, fz_seed *into) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    uint8_t *buf = (uint8_t *)malloc(MAXSEED);
    size_t n = fread(buf, 1, MAXSEED, f);
    fclose(f);
    if (!n) { free(buf); return -1; }
    into->d = buf;
    into->n = (uint32_t)n;
    return 0;
}

static void make_wav(fz_seed *into, uint32_t rate, uint16_t chans, int bits) {
    uint32_t frames = 400;
    uint32_t bytes  = frames * chans * (uint32_t)(bits / 8);
    uint8_t *buf = (uint8_t *)malloc(WAV_HDR_BYTES + bytes);
    wav_header(buf, rate, chans, frames);
    if (bits == 8) {
        buf[34] = 8; buf[35] = 0;
        buf[32] = (uint8_t)chans; buf[33] = 0;
        buf[28] = (uint8_t)(rate * chans); buf[29] = (uint8_t)((rate * chans) >> 8);
        buf[30] = (uint8_t)((rate * chans) >> 16); buf[31] = (uint8_t)((rate * chans) >> 24);
        buf[40] = (uint8_t)bytes; buf[41] = (uint8_t)(bytes >> 8);
        buf[42] = (uint8_t)(bytes >> 16); buf[43] = (uint8_t)(bytes >> 24);
    }
    uint8_t *d = buf + WAV_HDR_BYTES;
    for (uint32_t i = 0; i < frames; i++)
        for (uint16_t c = 0; c < chans; c++) {
            double v = sin(i * 0.07 + c);
            if (bits == 8) *d++ = (uint8_t)(128 + (int)(v * 100));
            else { int16_t s = (int16_t)(v * 20000); *d++ = (uint8_t)s; *d++ = (uint8_t)(s >> 8); }
        }
    into->d = buf;
    into->n = WAV_HDR_BYTES + bytes;
}

static void load_corpus(void) {
    static const char *names[] = {
        "test/seeds/mp3/mpeg1-cbr.mp3",
        "test/seeds/mp3/mpeg1-short.mp3",
        "test/seeds/mp3/mpeg1-mono.mp3",
        "test/seeds/mp3/mpeg1-vbr-toc.mp3",
        "test/seeds/mp3/mpeg2-lsf.mp3",
        "test/seeds/mp3/mpeg25-8khz.mp3",
    };
    for (unsigned i = 0; i < sizeof names / sizeof *names; i++)
        if (load_seed(names[i], &mp3_seeds[n_mp3_seeds]) == 0) n_mp3_seeds++;

    make_wav(&wav_seeds[n_wav_seeds++], 44100, 2, 16);
    make_wav(&wav_seeds[n_wav_seeds++], 8000,  1, 8);

    for (int i = 0; i < n_mp3_seeds; i++) any_seeds[n_any_seeds++] = mp3_seeds[i];
    for (int i = 0; i < n_wav_seeds; i++) any_seeds[n_any_seeds++] = wav_seeds[i];
}

static int16_t pcm[4096 * 2];

static void t_sniff(const uint8_t *d, uint32_t n) {
    mp3_sniff(d, n);
}

static void t_open(const uint8_t *d, uint32_t n) {
    const char *err = 0;
    mp3_t *m = mp3_open(d, n, &err);
    if (!m) return;
    (void)mp3_describe(m);
    (void)mp3_rate(m);
    (void)mp3_channels(m);
    (void)mp3_bitrate(m);
    (void)mp3_duration_ms(m);
    (void)mp3_position_ms(m);
    (void)mp3_done(m);
    mp3_close(m);
}

static void t_decode(const uint8_t *d, uint32_t n) {
    const char *err = 0;
    mp3_t *m = mp3_open(d, n, &err);
    if (!m) return;
    for (int i = 0; i < 96; i++)
        if (!mp3_read(m, pcm, 1024)) break;
    mp3_close(m);
}

static void t_step(const uint8_t *d, uint32_t n) {
    const char *err = 0;
    mp3_t *m = mp3_open(d, n, &err);
    if (!m) return;
    int idle = 0;
    for (int i = 0; i < 512 && idle < 8; i++)
        if (!mp3_step(m, pcm, 512)) idle++;
    mp3_close(m);
}

static void t_seek(const uint8_t *d, uint32_t n) {
    const char *err = 0;
    mp3_t *m = mp3_open(d, n, &err);
    if (!m) return;
    uint32_t dur = mp3_duration_ms(m);
    for (int k = 0; k < 8; k++) {
        uint32_t ms = ((uint32_t)d[(k * 37u) % n] << 8) | d[(k * 91u + 5u) % n];
        mp3_seek_ms(m, k & 1 ? ms : (dur ? ms % (dur + 1) : ms));
        for (int i = 0; i < 4; i++)
            if (!mp3_read(m, pcm, 1024)) break;
    }
    mp3_close(m);
}

static void t_wav(const uint8_t *d, uint32_t n) {
    wav_t w;
    const char *err = 0;
    if (!n || wav_open(d, n, &w, &err) != 0) return;
    for (int i = 0; i < 64; i++)
        if (!wav_read(&w, pcm, 1024)) break;
    (void)wav_duration_ms(&w);
    (void)wav_position_ms(&w);
    wav_seek_ms(&w, ((uint32_t)d[0] << 8) | d[n - 1]);
    wav_read(&w, pcm, 512);
    (void)wav_done(&w);
}

static void t_snd(const uint8_t *d, uint32_t n) {
    snd_t s;
    const char *err = 0;
    vfile = d;
    vfile_len = n;
    if (snd_open("fuzz.bin", &s, &err) != 0) return;
    (void)snd_describe(&s);
    (void)snd_duration_ms(&s);
    for (int i = 0; i < 48; i++)
        if (!snd_read(&s, pcm, 1024)) break;
    snd_seek_ms(&s, n ? (uint32_t)d[n / 2] * 41u : 0);
    for (int i = 0; i < 8; i++)
        if (!snd_step(&s, pcm, 512)) break;
    (void)snd_position_ms(&s);
    (void)snd_done(&s);
    snd_close(&s);
}

static int crc_xing_survives(void) {
    for (int i = 0; i < n_mp3_seeds; i++) {
        const uint8_t *d = mp3_seeds[i].d;
        uint32_t n = mp3_seeds[i].n;
        const char *err = "?";

        mp3_t *m = mp3_open(d, n, &err);
        if (!m) continue;
        if (!m->have_toc) { mp3_close(m); continue; }
        uint32_t want_frames = m->nframes;
        uint8_t  want_toc[100];
        memcpy(want_toc, m->toc, sizeof want_toc);
        mp3_close(m);

        hdr_t h;
        uint32_t at = id3v2_len(d, n), found = 0;
        for (; at + 4 <= n; at++)
            if (parse_header(d + at, n - at, &h) == 0) { found = 1; break; }
        if (!found || h.crc || at + h.bytes > n || h.bytes < 8) return -1;

        uint8_t *copy = (uint8_t *)malloc(n);
        memcpy(copy, d, n);
        memmove(copy + at + 6, copy + at + 4, h.bytes - 6);
        copy[at + 4] = copy[at + 5] = 0;
        copy[at + 1] &= (uint8_t)~1u;

        mp3_t *m2 = mp3_open(copy, n, &err);
        int ok = m2 && m2->have_toc && m2->nframes == want_frames &&
                 memcmp(m2->toc, want_toc, sizeof want_toc) == 0;
        if (m2) mp3_close(m2);
        free(copy);
        return ok ? 0 : -1;
    }
    return -1;
}

int fz_selftest(void) {
    fz_check_failures = 0;
    build_tables();

    FZ_CHECK(n_mp3_seeds == 6);
    FZ_CHECK(n_wav_seeds == 2);

    int symbols = 0, bad = 0;
    for (int t = 0; t < 34 && !bad; t++) {
        if (!htab[t].n) continue;
        for (int s = 0; s < htab[t].n; s++) {
            uint8_t bytes[4] = { 0, 0, 0, 0 };
            int len = htab[t].len[s];
            uint32_t code = htab[t].cod[s];
            for (int b = 0; b < len; b++)
                if ((code >> (len - 1 - b)) & 1) bytes[b >> 3] |= (uint8_t)(0x80u >> (b & 7));
            br_t br;
            br_init(&br, bytes, sizeof bytes);
            if (huff_sym(&br, root[t]) != s || (int)br.bit != len) { bad = 1; break; }
            symbols++;
        }
    }
    FZ_CHECK(!bad && symbols > 1000);

    if (n_mp3_seeds) {
        const fz_seed *sd = &mp3_seeds[0];
        FZ_CHECK(mp3_sniff(sd->d, sd->n) == 1);
        const char *err = "?";
        mp3_t *m = mp3_open(sd->d, sd->n, &err);
        FZ_CHECK(m != NULL);
        if (m) {
            FZ_CHECK(mp3_rate(m) == 44100);
            FZ_CHECK(mp3_channels(m) >= 1 && mp3_channels(m) <= 2);
            uint32_t got = mp3_read(m, pcm, 2048);
            FZ_CHECK(got == 2048);
            int loud = 0;
            for (uint32_t i = 0; i < got * 2; i++) if (pcm[i]) loud = 1;
            FZ_CHECK(loud);
            mp3_close(m);
        }
        FZ_CHECK(crc_xing_survives() == 0);
    }

    if (n_wav_seeds) {
        wav_t w;
        const char *err = "?";
        FZ_CHECK(wav_open(wav_seeds[0].d, wav_seeds[0].n, &w, &err) == 0);
        FZ_CHECK(w.rate == 44100 && w.channels == 2 && w.bits == 16);
        FZ_CHECK(wav_read(&w, pcm, 256) == 256);
        FZ_CHECK(mp3_sniff(wav_seeds[0].d, wav_seeds[0].n) == 0);

        snd_t s;
        vfile = wav_seeds[0].d; vfile_len = wav_seeds[0].n;
        FZ_CHECK(snd_open("x.wav", &s, &err) == 0);
        FZ_CHECK(s.kind == SND_WAV);
        snd_close(&s);
        if (n_mp3_seeds) {
            vfile = mp3_seeds[0].d; vfile_len = mp3_seeds[0].n;
            FZ_CHECK(snd_open("x.mp3", &s, &err) == 0);
            FZ_CHECK(s.kind == SND_MP3);
            snd_close(&s);
        }
    }

    return fz_check_failures;
}

static fz_target targets[] = {
    { "mp3sniff",  t_sniff,  mp3_seeds, 0, 1 },
    { "mp3open",   t_open,   mp3_seeds, 0, 1 },
    { "mp3decode", t_decode, mp3_seeds, 0, 1 },
    { "mp3step",   t_step,   mp3_seeds, 0, 1 },
    { "mp3seek",   t_seek,   mp3_seeds, 0, 1 },
    { "wav",       t_wav,    wav_seeds, 0, 1 },
    { "snd",       t_snd,    any_seeds, 0, 1 },
};

int main(int argc, char **argv) {
    load_corpus();
    for (unsigned i = 0; i < sizeof targets / sizeof *targets; i++) {
        if (targets[i].corpus == mp3_seeds) targets[i].ncorpus = n_mp3_seeds;
        else if (targets[i].corpus == wav_seeds) targets[i].ncorpus = n_wav_seeds;
        else targets[i].ncorpus = n_any_seeds;
    }
    return fz_main(argc, argv, targets, (int)(sizeof targets / sizeof *targets));
}

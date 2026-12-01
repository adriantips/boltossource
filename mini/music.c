#include <stdint.h>
#include "mini.h"
#include "music.h"
#include "sound.h"
#include "hget.h"
#include "fmp4.h"
#include "aac.h"
#include "web.h"
#include "kheap.h"
#include "kprintf.h"
#include "string.h"
#include "stdio.h"
#include "stdlib.h"

#define SLOTS 7
#define AHEAD 4
#define MAXFR 2048

enum { ST_NONE, ST_TRACK, ST_RESOLVE, ST_LIST, ST_INIT, ST_STREAM };
enum { SL_FREE = 0, SL_LOADING, SL_READY };

typedef struct { int idx, st; uint8_t *data; uint32_t len; fmp4_frame_t *fr; int nfr; int64_t first; } slot_t;
typedef struct { char *url; uint32_t start_ms, dur_ms; } seg_t;
typedef struct { uint64_t ring; int64_t sample; uint32_t n; } run_t;

static struct {
    int      state, step, http_err, refresh, reauth;
    char     msg[128];
    char    *track, *src, *list, *init_url;
    seg_t   *seg; int nseg;
    fmp4_init_t init;
    aac     *dec;
    int      rate, len_ms, start_ms, start_paused;
    slot_t   slot[SLOTS];
    int      dl_idx;
    int      fails;
    uint64_t retry_at;
    hget_t  *h;
    int      play_seg, play_fr, seek_pending, bad;
    int16_t  pcm[2048 * 2]; int pcm_n, pcm_at;
    int64_t  next_sample, drop_until;
    int      eof; uint64_t eof_ring;
    run_t    run[16]; int nrun;
    uint32_t gen;
    int64_t  hold, last_pos;
    int      ended;
} M = { .dl_idx = -1 };

static char *dup(const char *s) {
    size_t n = strlen(s);
    char *d = kmalloc(n + 1);
    if (d) memcpy(d, s, n + 1);
    return d;
}
static void freestr(char **p) { if (*p) kfree(*p); *p = 0; }

static void say(const char *m) { snprintf(M.msg, sizeof M.msg, "%s", m); }

static void fail(const char *why) {
    M.state = MU_ERROR;
    say(why);
    sound_stop(&M);
    if (M.h) hget_cancel(M.h);
    M.dl_idx = -1;
    kprintf("[music] %s\n", why);
}

static void slot_free(slot_t *s) {
    if (s->data) kfree(s->data);
    if (s->fr) kfree(s->fr);
    memset(s, 0, sizeof *s);
    s->idx = -1;
}

static slot_t *slot_of(int idx) {
    for (int i = 0; i < SLOTS; i++) if (M.slot[i].st != SL_FREE && M.slot[i].idx == idx) return &M.slot[i];
    return 0;
}

static void segs_free(void) {
    for (int i = 0; i < M.nseg; i++) freestr(&M.seg[i].url);
    if (M.seg) kfree(M.seg);
    M.seg = 0; M.nseg = 0;
}

static int64_t ms_to_s(int64_t ms) { return ms * M.rate / 1000; }
static int s_to_ms(int64_t s) { return M.rate ? (int)(s * 1000 / M.rate) : 0; }

static int seg_at_ms(int ms) {
    int k = 0;
    for (int i = 0; i < M.nseg; i++) if ((int)M.seg[i].start_ms <= ms) k = i;
    return k;
}

static void note_run(uint64_t ring, int64_t sample, int n) {
    run_t *r = M.nrun ? &M.run[M.nrun - 1] : 0;
    if (r && r->ring + r->n == ring && r->sample + r->n == sample) { r->n += (uint32_t)n; return; }
    if (M.nrun == 16) { memmove(M.run, M.run + 1, 15 * sizeof(run_t)); M.nrun--; }
    M.run[M.nrun++] = (run_t){ ring, sample, (uint32_t)n };
}

static int decode_one(void) {
    for (int guard = 0; guard < 4096; guard++) {
        if (M.eof) return 0;
        if (M.play_seg >= M.nseg) { M.eof = 1; return 0; }
        slot_t *s = slot_of(M.play_seg);
        if (!s || s->st != SL_READY) return 0;
        if (M.seek_pending) {
            int64_t fi = (M.drop_until - s->first) / 1024;
            M.play_fr = fi > 0 ? (int)fi - 1 : 0;
            M.seek_pending = 0;
        }
        if (M.play_fr >= s->nfr) { M.play_seg++; M.play_fr = 0; continue; }
        fmp4_frame_t *f = &s->fr[M.play_fr];
        int64_t fs = s->first + (int64_t)M.play_fr * 1024;
        M.play_fr++;
        int m = aac_decode(M.dec, s->data + f->off, (int)f->size, M.pcm);
        if (m < 0) { M.bad++; m = 1024; }
        M.pcm_n = m; M.pcm_at = 0; M.next_sample = fs;
        if (fs + m <= M.drop_until) { M.pcm_n = 0; continue; }
        if (fs < M.drop_until) { M.pcm_at = (int)(M.drop_until - fs); M.next_sample = M.drop_until; }
        return 1;
    }
    return 0;
}

static int fill(int16_t *lr, int frames, void *ctx) {
    (void)ctx;
    uint64_t wr = sound_written();
    int out = 0;
    while (out < frames) {
        if (M.pcm_at < M.pcm_n) {
            int k = M.pcm_n - M.pcm_at;
            if (k > frames - out) k = frames - out;
            memcpy(lr + out * 2, M.pcm + M.pcm_at * 2, (size_t)k * 4);
            note_run(wr + (uint64_t)out, M.next_sample, k);
            M.pcm_at += k; M.next_sample += k; out += k;
            continue;
        }
        int was_eof = M.eof;
        if (!decode_one()) {
            if (M.eof && !was_eof) M.eof_ring = wr + (uint64_t)out;
            break;
        }
    }
    return out;
}

static int64_t pos_now(void) {
    if (M.state != MU_PLAYING) return M.hold;
    uint64_t played = sound_played();
    for (int i = M.nrun - 1; i >= 0; i--)
        if (M.run[i].ring <= played) {
            uint64_t d = played - M.run[i].ring;
            if (d > M.run[i].n) d = M.run[i].n;
            return M.run[i].sample + (int64_t)d;
        }
    return M.drop_until;
}

static void seek_samples(int64_t t) {
    int64_t end = ms_to_s(M.len_ms);
    if (t < 0) t = 0;
    if (end && t > end) t = end;
    int k = seg_at_ms(s_to_ms(t));
    M.play_seg = k; M.play_fr = 0; M.seek_pending = 1;
    M.drop_until = t;
    M.pcm_n = M.pcm_at = 0;
    M.eof = 0;
    M.nrun = 0;
    if (M.dec) aac_reset(M.dec);
    for (int i = 0; i < SLOTS; i++) {
        slot_t *s = &M.slot[i];
        if (s->st == SL_FREE || (s->idx >= k && s->idx < k + AHEAD + 1)) continue;
        if (s->st == SL_LOADING) { hget_cancel(M.h); M.dl_idx = -1; }
        slot_free(s);
    }
    M.hold = M.last_pos = t;
}

static void begin_play(void) {
    sound_start(M.rate, fill, &M);
    M.gen = sound_gen();
    M.nrun = 0;
    M.state = MU_PLAYING;
    M.msg[0] = 0;
}

static void step_start(void) {
    const char *u = M.step == ST_TRACK ? M.track : M.step == ST_RESOLVE ? M.src : M.step == ST_LIST ? M.list : M.init_url;
    if (!u) { fail("Nothing to load"); return; }
    if (hget_start(M.h, u) < 0) M.retry_at = now_ms() + 1000;
}

static void retry_or_fail(const char *why) {
    if (++M.fails > 3) { fail(why); return; }
    M.retry_at = now_ms() + 1000u * (uint32_t)M.fails;
    kprintf("[music] %s; trying again\n", why);
    if (M.step != ST_STREAM) step_start();
}

static uint32_t parse_ms(const char *p) {
    uint32_t ms = 0, frac = 0, scale = 1000;
    while (*p >= '0' && *p <= '9') ms = ms * 10 + (uint32_t)(*p++ - '0');
    ms *= 1000;
    if (*p == '.') for (p++; *p >= '0' && *p <= '9'; p++) if (scale > 1) { scale /= 10; frac += (uint32_t)(*p - '0') * scale; }
    return ms + frac;
}

// 1: a master list (M.list now names the variant), 0: segments read, <0: can't play it.
static int parse_list(char *b, uint32_t n) {
    char *abs = kmalloc(2048);
    if (!abs) return -1;
    int cap = 0, cnt = 0, master_next = 0, have_inf = 0;
    uint32_t dur = 0, at = 0;
    seg_t *seg = 0;
    char *init = 0;
    int r = 0;
    for (uint32_t i = 0; i < n && r == 0; ) {
        char *line = b + i;
        uint32_t e = i;
        while (e < n && b[e] != '\n') e++;
        uint32_t le = e;
        if (le > i && b[le - 1] == '\r') le--;
        b[le] = 0;
        i = e + 1;
        if (!strncmp(line, "#EXT-X-STREAM-INF", 17)) master_next = 1;
        else if (!strncmp(line, "#EXT-X-KEY:", 11) && !strstr(line, "METHOD=NONE")) r = -2;
        else if (!strncmp(line, "#EXT-X-MAP:", 11)) {
            char *q = strstr(line, "URI=\"");
            if (q) {
                q += 5;
                char *qe = strchr(q, '"');
                if (qe) *qe = 0;
                url_resolve(M.list, q, abs, 2048);
                if (init) kfree(init);
                init = dup(abs);
            }
        } else if (!strncmp(line, "#EXTINF:", 8)) { dur = parse_ms(line + 8); have_inf = 1; }
        else if (line[0] && line[0] != '#') {
            url_resolve(M.list, line, abs, 2048);
            if (master_next) { freestr(&M.list); M.list = dup(abs); r = 1; break; }
            if (!have_inf) continue;
            if (cnt == cap) {
                int nc = cap ? cap * 2 : 64;
                seg_t *ns = kmalloc((size_t)nc * sizeof(seg_t));
                if (!ns) { r = -1; break; }
                if (seg) { memcpy(ns, seg, (size_t)cnt * sizeof(seg_t)); kfree(seg); }
                seg = ns; cap = nc;
            }
            seg[cnt].url = dup(abs);
            seg[cnt].start_ms = at;
            seg[cnt].dur_ms = dur;
            at += dur;
            cnt++;
            have_inf = 0;
        }
    }
    kfree(abs);
    if (r == 0 && (!cnt || !init)) r = -3;
    if (r != 0) {
        for (int k = 0; k < cnt; k++) if (seg[k].url) kfree(seg[k].url);
        if (seg) kfree(seg);
        if (init) kfree(init);
        return r;
    }
    if (M.refresh && cnt == M.nseg) {
        for (int k = 0; k < cnt; k++) { freestr(&M.seg[k].url); M.seg[k].url = seg[k].url; }
        kfree(seg);
    } else {
        segs_free();
        M.seg = seg; M.nseg = cnt;
    }
    freestr(&M.init_url);
    M.init_url = init;
    if (!M.len_ms || M.len_ms > (int)at + 2000) M.len_ms = (int)at;
    return 0;
}

// SoundCloud's track JSON: the best plain HLS AAC stream, with the client id and the track's pass.
static int pick_stream(char *b, uint32_t n) {
    jarena *ar = 0;
    jv *t = json_parse(b, (int)n, &ar);
    const jv *best = 0;
    int score = -1;
    const jv *tcs = json_path(t, "media.transcodings");
    for (const jv *c = tcs ? tcs->kid : 0; c; c = c->next) {
        const char *proto = json_s(json_path(c, "format.protocol")), *mime = json_s(json_path(c, "format.mime_type"));
        const char *preset = json_s(json_get(c, "preset"));
        if (strcmp(proto, "hls")) continue;
        int sc = !strcmp(preset, "aac_160k") ? 3 : !strncmp(preset, "aac_", 4) ? 2 : strstr(mime, "audio/mp4") ? 1 :
                 strstr(mime, "mpegurl") ? 0 : -1;
        if (sc > score) { score = sc; best = c; }
    }
    if (!best) {
        int blocked = !strcmp(json_s(json_get(t, "policy")), "BLOCK");
        json_free(ar);
        fail(blocked ? "SoundCloud doesn't play this one in your country" : "SoundCloud has no stream this can play");
        return -1;
    }
    if (!M.len_ms) M.len_ms = (int)json_i(json_get(t, "duration"));
    char cid[64] = "", *u = kmalloc(2048);
    if (!u) { json_free(ar); fail("Out of memory"); return -1; }
    url_param(M.track, "client_id", cid, sizeof cid);
    const char *auth = json_s(json_get(t, "track_authorization"));
    snprintf(u, 2048, "%s%cclient_id=%s%s%s", json_s(json_get(best, "url")), strchr(json_s(json_get(best, "url")), '?') ? '&' : '?',
             cid, auth[0] ? "&track_authorization=" : "", auth);
    freestr(&M.src);
    M.src = dup(u);
    kfree(u);
    kprintf("[music] stream %s\n", json_s(json_get(best, "preset")));
    json_free(ar);
    return 0;
}

static void setup_done(void) {
    int st = hget_status(M.h);
    uint32_t n;
    char *b = (char *)hget_body(M.h, &n);
    if ((st == 401 || st == 403) && M.step == ST_RESOLVE && M.track && !M.reauth) {
        M.reauth = 1;
        M.step = ST_TRACK;
        step_start();
        return;
    }
    if (st != 200) {
        char w[96];
        M.http_err = st;
        snprintf(w, sizeof w, st == 401 || st == 403 ? "SoundCloud turned the stream down (%d)" :
                               st == 404 ? "SoundCloud doesn't have this stream (%d)" : "SoundCloud said %d", st);
        if (st >= 500) retry_or_fail(w); else fail(w);
        return;
    }
    M.fails = 0;
    if (M.step == ST_TRACK) {
        if (pick_stream(b, n) == 0) { M.step = ST_RESOLVE; step_start(); }
        return;
    }
    if (M.step == ST_RESOLVE) {
        jarena *ar = 0;
        jv *root = json_parse(b, (int)n, &ar);
        const char *u = root ? json_s(json_get(root, "url")) : "";
        if (!u[0]) { json_free(ar); fail("SoundCloud's answer had no stream in it"); return; }
        freestr(&M.list);
        M.list = dup(u);
        json_free(ar);
        M.step = ST_LIST;
        step_start();
        return;
    }
    if (M.step == ST_LIST) {
        int r = parse_list(b, n);
        if (r == 1) { step_start(); return; }
        if (r == -2) { fail("This track is protected (SoundCloud Go+)"); return; }
        if (r < 0) { fail("The stream's list couldn't be read"); return; }
        M.reauth = 0;
        if (M.refresh) { M.refresh = 0; M.step = ST_STREAM; return; }
        M.step = ST_INIT;
        step_start();
        return;
    }
    if (M.step == ST_INIT) {
        if (fmp4_init((const uint8_t *)b, n, &M.init) || !M.init.asc_len) { fail("The stream isn't AAC in MP4"); return; }
        if (M.dec) aac_close(M.dec);
        M.dec = aac_open(M.init.asc, M.init.asc_len);
        if (!M.dec) { fail("The stream's AAC flavour isn't one this plays"); return; }
        M.rate = aac_rate(M.dec);
        if (M.rate != 44100 && M.rate != 48000) {
            char w[80]; snprintf(w, sizeof w, "The stream is at %d Hz, which this can't play yet", M.rate);
            fail(w); return;
        }
        kprintf("[music] %d segments, %d s, AAC %d Hz %d ch\n", M.nseg, M.len_ms / 1000, M.rate, aac_channels(M.dec));
        M.step = ST_STREAM;
        seek_samples(ms_to_s(M.start_ms));
        say("Loading\x85");
    }
}

static void got_segment(slot_t *s) {
    int st = hget_status(M.h);
    if (st == 401 || st == 403 || st == 410) {
        slot_free(s);
        M.dl_idx = -1;
        if (!M.src || strstr(M.src, ".m3u8") || ++M.fails > 3) { fail("The stream's links ran out"); return; }
        kprintf("[music] the segment links expired (%d); asking again\n", st);
        M.refresh = 1;
        M.step = ST_RESOLVE;
        step_start();
        return;
    }
    if (st != 200) {
        char w[64]; snprintf(w, sizeof w, "A piece of the stream failed (%d)", st);
        slot_free(s); M.dl_idx = -1;
        retry_or_fail(w);
        return;
    }
    uint32_t n;
    uint8_t *d = hget_take(M.h, &n);
    fmp4_frame_t *fr = kmalloc(MAXFR * sizeof(fmp4_frame_t));
    uint64_t dts = 0;
    int k = d && fr ? fmp4_frames(d, n, fr, MAXFR, &dts) : -1;
    if (k <= 0 || k > MAXFR) {
        if (d) kfree(d);
        if (fr) kfree(fr);
        slot_free(s); M.dl_idx = -1;
        retry_or_fail("A piece of the stream couldn't be read");
        return;
    }
    s->data = d; s->len = n; s->fr = fr; s->nfr = k;
    uint32_t ts = M.init.timescale ? M.init.timescale : (uint32_t)M.rate;
    s->first = (int64_t)(dts * (uint64_t)M.rate / ts) - M.init.skip;
    s->st = SL_READY;
    M.dl_idx = -1;
    M.fails = 0;
}

static void stream_poll(void) {
    uint64_t now = now_ms();
    if (M.state == MU_PLAYING) {
        if (!sound_active(&M)) {
            M.hold = M.last_pos; M.state = MU_PAUSED; say("Paused");
        } else if (sound_gen() != M.gen) {
            seek_samples(M.last_pos);
            sound_flush();
            M.gen = sound_gen();
        } else M.last_pos = pos_now();
        if (M.state == MU_PLAYING && M.eof && sound_played() >= M.eof_ring) {
            M.hold = M.last_pos = ms_to_s(M.len_ms);
            M.state = MU_ENDED; M.ended = 1;
            sound_stop(&M);
            say("");
            kprintf("[music] the end\n");
            return;
        }
    }
    int cur = seg_at_ms(s_to_ms(M.state == MU_PLAYING ? M.last_pos : M.hold));
    for (int i = 0; i < SLOTS; i++)
        if (M.slot[i].st == SL_READY && (M.slot[i].idx < cur || M.slot[i].idx > M.play_seg + AHEAD)) slot_free(&M.slot[i]);
    if (M.dl_idx < 0 && now >= M.retry_at) {
        for (int idx = M.play_seg; idx < M.play_seg + AHEAD && idx < M.nseg; idx++) {
            if (slot_of(idx)) continue;
            slot_t *s = 0;
            for (int i = 0; i < SLOTS && !s; i++) if (M.slot[i].st == SL_FREE) s = &M.slot[i];
            if (!s) break;
            s->idx = idx; s->st = SL_LOADING;
            M.dl_idx = idx;
            if (hget_start(M.h, M.seg[idx].url) < 0) { slot_free(s); M.dl_idx = -1; retry_or_fail(hget_error(M.h)); }
            break;
        }
    }
    if (M.dl_idx >= 0) {
        slot_t *s = slot_of(M.dl_idx);
        int busy = M.state == MU_LOADING || music_buffering();
        int r = hget_poll(M.h, busy ? 15 : 4);
        if (!s) M.dl_idx = -1;
        else if (r == HG_DONE) got_segment(s);
        else if (r == HG_FAILED || r == HG_IDLE) { slot_free(s); M.dl_idx = -1; retry_or_fail(hget_error(M.h)); }
    }
    if (M.state == MU_LOADING) {
        slot_t *s = slot_of(M.play_seg);
        if (s && s->st == SL_READY) {
            if (M.start_paused) { M.state = MU_PAUSED; M.hold = M.drop_until; say("Paused"); }
            else begin_play();
        }
    }
}

int music_open(const char *url, int len_ms, int start_ms, int paused) {
    music_close();
    if (!M.h) M.h = hget_new(8u << 20);
    if (!M.h) { fail("Out of memory"); return -1; }
    M.len_ms = len_ms;
    M.start_ms = start_ms > 0 ? start_ms : 0;
    M.start_paused = paused;
    M.http_err = 0;
    M.fails = 0; M.retry_at = 0;
    M.state = MU_LOADING;
    if (strstr(url, ".m3u8")) { M.list = dup(url); M.step = ST_LIST; }
    else if (strstr(url, "api-v2.soundcloud.com/tracks/")) { M.track = dup(url); M.step = ST_TRACK; }
    else { M.src = dup(url); M.step = ST_RESOLVE; }
    say("Asking SoundCloud for the stream\x85");
    step_start();
    return 0;
}

void music_poll(void) {
    if (M.state == MU_IDLE || M.state == MU_ERROR) return;
    if (M.step != ST_STREAM) {
        if (M.refresh && M.state == MU_PLAYING && sound_active(&M)) M.last_pos = pos_now();
        if (now_ms() < M.retry_at) return;
        int r = hget_poll(M.h, 8);
        if (r == HG_DONE) setup_done();
        else if (r == HG_FAILED) retry_or_fail(hget_error(M.h));
        else if (r == HG_IDLE) step_start();
        return;
    }
    if (M.state == MU_ENDED) return;
    stream_poll();
}

void music_pause(void) {
    if (M.state == MU_PLAYING) {
        M.hold = M.last_pos = pos_now();
        sound_stop(&M);
        M.state = MU_PAUSED;
        say("Paused");
    } else if (M.state == MU_LOADING) M.start_paused = 1;
}

void music_resume(void) {
    if (M.state == MU_ENDED) { M.state = MU_PAUSED; M.hold = 0; }
    if (M.state == MU_LOADING) { M.start_paused = 0; return; }
    if (M.state != MU_PAUSED) return;
    seek_samples(M.hold);
    M.start_paused = 0;
    slot_t *s = slot_of(M.play_seg);
    if (s && s->st == SL_READY) begin_play();
    else { M.state = MU_LOADING; say("Loading\x85"); }
}

void music_toggle(void) {
    if (M.state == MU_PLAYING) music_pause();
    else if (M.state == MU_LOADING) M.start_paused = !M.start_paused;
    else music_resume();
}

void music_seek_ms(int ms) {
    if (M.state == MU_IDLE || M.state == MU_ERROR) return;
    if (M.step != ST_STREAM) { M.start_ms = ms < 0 ? 0 : ms; return; }
    if (M.state == MU_ENDED) M.state = MU_PAUSED;
    if (M.len_ms && ms > M.len_ms - 500) ms = M.len_ms - 500;
    seek_samples(ms_to_s(ms));
    if (M.state == MU_PLAYING) {
        slot_t *s = slot_of(M.play_seg);
        if (s && s->st == SL_READY) { sound_flush(); M.gen = sound_gen(); M.nrun = 0; }
        else { sound_stop(&M); M.state = MU_LOADING; say("Loading\x85"); }
    }
}

void music_close(void) {
    sound_stop(&M);
    if (M.h) hget_cancel(M.h);
    for (int i = 0; i < SLOTS; i++) slot_free(&M.slot[i]);
    segs_free();
    freestr(&M.track); freestr(&M.src); freestr(&M.list); freestr(&M.init_url);
    if (M.dec) aac_close(M.dec);
    M.dec = 0;
    hget_t *h = M.h;
    memset(&M, 0, sizeof M);
    M.h = h;
    M.dl_idx = -1;
    for (int i = 0; i < SLOTS; i++) M.slot[i].idx = -1;
}

int music_state(void) { return M.state; }
int music_buffering(void) {
    if (M.state == MU_LOADING) return 1;
    if (M.state != MU_PLAYING || M.eof) return 0;
    slot_t *s = slot_of(M.play_seg);
    return (!s || s->st != SL_READY) && sound_buffered_ms() < 100;
}
int music_pos_ms(void) {
    if (M.state == MU_IDLE) return 0;
    if (M.step != ST_STREAM && !M.refresh) return M.start_ms;
    if (M.state == MU_PLAYING) return s_to_ms(M.last_pos);
    if (M.state == MU_LOADING) return s_to_ms(M.drop_until);
    return s_to_ms(M.hold);
}
int music_len_ms(void) { return M.len_ms; }
int music_ahead_ms(void) {
    int ms = 0, pos = music_pos_ms();
    for (int i = 0; i < SLOTS; i++) {
        slot_t *s = &M.slot[i];
        if (s->st != SL_READY || s->idx >= M.nseg) continue;
        int a = (int)M.seg[s->idx].start_ms, b = a + (int)M.seg[s->idx].dur_ms;
        if (b > pos) ms += b - (a > pos ? a : pos);
    }
    return ms;
}
int music_http_error(void) { return M.http_err; }
int music_take_ended(void) { int e = M.ended; M.ended = 0; return e; }
const char *music_msg(void) { return M.msg; }

int music_debug(char *out, int cap) {
    static const char *const names[] = { "idle", "loading", "playing", "paused", "ended", "error" };
    int n = snprintf(out, (size_t)cap, "music: %s%s, step %d, %d/%d ms, ahead %d ms, %d segments, decode seg %d frame %d, "
                     "bad frames %d, sound %d ms queued, %d underruns\n%s\n",
                     names[M.state], music_buffering() ? " (buffering)" : "", M.step, music_pos_ms(), M.len_ms,
                     music_ahead_ms(), M.nseg, M.play_seg, M.play_fr, M.bad, sound_buffered_ms(), sound_underruns(), M.msg);
    for (int i = 0; i < SLOTS; i++)
        if (M.slot[i].st != SL_FREE)
            n += snprintf(out + n, (size_t)(cap - n), "  slot %d: segment %d %s, %u bytes, %d frames\n", i, M.slot[i].idx,
                          M.slot[i].st == SL_READY ? "ready" : "loading", M.slot[i].len, M.slot[i].nfr);
    return n;
}

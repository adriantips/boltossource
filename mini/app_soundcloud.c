#include <stdint.h>
#include "ui.h"
#include "web.h"
#include "fs.h"
#include "hget.h"
#include "music.h"
#include "sound.h"
#include "image.h"
#include "kheap.h"
#include "kprintf.h"
#include "string.h"
#include "stdio.h"
#include "stdlib.h"

#define API "https://api-v2.soundcloud.com/"
#define SEED_CID "9jxFKcjbLJBh4lVn35d7CIMYIGb6OboF"
#define DIR "/Music"
#define PLDIR "/Music/Playlists"
#define ORANGE 0xFF5500

enum { K_TRACK, K_PLAYLIST, K_USER, K_HEAD, K_GENRE };

typedef struct {
    uint64_t id, uid;
    int      ms;
    uint32_t plays, likes, count;
    uint8_t  kind, preview, blocked, on;
    char     title[96], artist[64], art[200], wave[100];
} item_t;

typedef struct { item_t *v; int n, cap; } list_t;

typedef struct {
    list_t L;
    int    sel, top, busy;
    char   title[96], sub[160], err[128];
    uint64_t id;
} view_t;

#define MAXPL 32
typedef struct { char name[64]; view_t v; } pl_t;

enum { V_FORYOU, V_SEARCH, V_LIKES, V_HISTORY, V_QUEUE, V_PL, V_REMOTE, V_ARTIST, V_NOW };
enum { F_SIDE, F_LIST, F_INPUT };
enum { REP_OFF, REP_ALL, REP_ONE };

static const char *const genres[] = { "Hip hop", "Electronic", "Pop", "Rock", "Lo-fi", "House", "R&B", "Indie",
                                      "Jazz", "Classical", "Ambient", "Techno", "Latin", "Drum & bass", "Metal",
                                      "Country", "Afrobeats", "K-pop" };
#define NGENRE ((int)(sizeof genres / sizeof genres[0]))

static struct {
    int      inited;
    char     cid[40];
    view_t   foryou, likes, hist, queue, remote, artist;
    view_t   search[3];
    int      stab;
    char     query[96];
    pl_t     pl[MAXPL];
    int      npl;
    int      view, plv, focus, side;
    int      back[8], nback;
    char     input[96];
    int      naming, renaming;
    int      picker, psel;
    item_t   pick;
    int      confirm_del;
    list_t   mix, trend, cur;
    int      fy_pending;
    uint64_t fy_at;
    item_t   now;
    int      have_now, qi;
    int      shuffle, repeat, autoplay;
    uint32_t genres;
    int     *order; int norder;
    uint64_t err_at;
    int      cid_retry, refetch;
    uint8_t  wave[240]; int nwave; uint64_t wave_id; int wave_state;
    uint64_t last_pos_draw;
    int      last_state;
} A;

// ---- lists ----

static void lclear(list_t *l) { l->n = 0; }
static item_t *lpush(list_t *l) {
    if (l->n == l->cap) {
        int nc = l->cap ? l->cap * 2 : 32;
        item_t *v = kmalloc((size_t)nc * sizeof(item_t));
        if (!v) return 0;
        if (l->v) { memcpy(v, l->v, (size_t)l->n * sizeof(item_t)); kfree(l->v); }
        l->v = v; l->cap = nc;
    }
    item_t *it = &l->v[l->n++];
    memset(it, 0, sizeof *it);
    return it;
}
static int lfind(const list_t *l, uint64_t id, int kind) {
    for (int i = 0; i < l->n; i++) if (l->v[i].id == id && l->v[i].kind == kind) return i;
    return -1;
}
static void ldel(list_t *l, int i) {
    if (i < 0 || i >= l->n) return;
    memmove(&l->v[i], &l->v[i + 1], (size_t)(l->n - i - 1) * sizeof(item_t));
    l->n--;
}
static void linsert_front(list_t *l, const item_t *it) {
    if (!lpush(l)) return;
    memmove(&l->v[1], &l->v[0], (size_t)(l->n - 1) * sizeof(item_t));
    l->v[0] = *it;
}

static void cp(char *dst, int cap, const char *utf8) {
    utf8_to_cp1252(utf8, (int)strlen(utf8), dst, cap);
    for (char *p = dst; *p; p++) if (*p == '\t' || *p == '\n' || *p == '\r') *p = ' ';
}
static void cpurl(char *dst, int cap, const char *s) {
    if ((int)strlen(s) >= cap) { dst[0] = 0; return; }
    snprintf(dst, (size_t)cap, "%s", s);
}

static void item_track(item_t *it, const jv *t) {
    memset(it, 0, sizeof *it);
    it->kind = K_TRACK;
    it->id = (uint64_t)json_i(json_get(t, "id"));
    const jv *u = json_get(t, "user");
    cp(it->title, sizeof it->title, json_s(json_get(t, "title")));
    cp(it->artist, sizeof it->artist, json_s(json_get(u, "username")));
    it->uid = (uint64_t)json_i(json_get(u, "id"));
    it->ms = (int)json_i(json_get(t, "duration"));
    int full = (int)json_i(json_get(t, "full_duration"));
    const char *pol = json_s(json_get(t, "policy"));
    it->preview = !strcmp(pol, "SNIP") || (full && full > it->ms + 2000);
    it->blocked = !strcmp(pol, "BLOCK");
    it->plays = (uint32_t)json_i(json_get(t, "playback_count"));
    it->likes = (uint32_t)json_i(json_get(t, "likes_count"));
    const char *a = json_s(json_get(t, "artwork_url"));
    if (!a[0]) a = json_s(json_get(u, "avatar_url"));
    cpurl(it->art, sizeof it->art, a);
    cpurl(it->wave, sizeof it->wave, json_s(json_get(t, "waveform_url")));
}

static void item_playlist(item_t *it, const jv *p) {
    memset(it, 0, sizeof *it);
    it->kind = K_PLAYLIST;
    it->id = (uint64_t)json_i(json_get(p, "id"));
    cp(it->title, sizeof it->title, json_s(json_get(p, "title")));
    cp(it->artist, sizeof it->artist, json_s(json_path(p, "user.username")));
    it->count = (uint32_t)json_i(json_get(p, "track_count"));
    it->likes = (uint32_t)json_i(json_get(p, "likes_count"));
    it->ms = (int)json_i(json_get(p, "duration"));
    const char *a = json_s(json_get(p, "artwork_url"));
    if (!a[0]) a = json_s(json_get(json_at(json_get(p, "tracks"), 0), "artwork_url"));
    if (!a[0]) a = json_s(json_path(p, "user.avatar_url"));
    cpurl(it->art, sizeof it->art, a);
}

static void item_user(item_t *it, const jv *u) {
    memset(it, 0, sizeof *it);
    it->kind = K_USER;
    it->id = (uint64_t)json_i(json_get(u, "id"));
    cp(it->title, sizeof it->title, json_s(json_get(u, "username")));
    const char *fn = json_s(json_get(u, "full_name")), *city = json_s(json_get(u, "city"));
    cp(it->artist, sizeof it->artist, fn[0] ? fn : city);
    it->count = (uint32_t)json_i(json_get(u, "followers_count"));
    it->likes = (uint32_t)json_i(json_get(u, "track_count"));
    cpurl(it->art, sizeof it->art, json_s(json_get(u, "avatar_url")));
}

static void head(list_t *l, const char *title, const char *sub) {
    item_t *h = lpush(l);
    if (!h) return;
    h->kind = K_HEAD;
    snprintf(h->title, sizeof h->title, "%s", title);
    snprintf(h->artist, sizeof h->artist, "%s", sub ? sub : "");
}

// ---- the library on the card ----

static void save_list(const char *path, const list_t *l) {
    if (!fs_ready()) return;
    fs_mkdir(DIR);
    if (!strncmp(path, PLDIR, strlen(PLDIR))) fs_mkdir(PLDIR);
    uint32_t cap = (uint32_t)l->n * 600 + 64, o = 0;
    char *b = kmalloc(cap);
    if (!b) return;
    for (int i = 0; i < l->n; i++) {
        const item_t *t = &l->v[i];
        if (t->kind != K_TRACK) continue;
        o += (uint32_t)snprintf(b + o, cap - o, "%llu\t%d\t%llu\t%u\t%u\t%s\t%s\t%s\t%s\n", (unsigned long long)t->id, t->ms,
                                (unsigned long long)t->uid, t->plays, t->likes, t->title, t->artist, t->art, t->wave);
    }
    if (fs_write(path, b, o)) kprintf("[sc] couldn't save %s: %s\n", path, fs_why());
    kfree(b);
}

static void load_list(const char *path, list_t *l) {
    char *d; uint32_t n;
    lclear(l);
    if (fs_read(path, &d, &n)) return;
    char *p = d, *end = d + n;
    while (p < end) {
        char *e = p;
        while (e < end && *e != '\n') e++;
        *e = 0;
        char *f[9]; int k = 0;
        for (char *q = p; k < 9; ) {
            f[k++] = q;
            char *t = strchr(q, '\t');
            if (!t) break;
            *t = 0; q = t + 1;
        }
        if (k >= 7) {
            item_t *t = lpush(l);
            if (t) {
                t->kind = K_TRACK;
                t->id = strtoull(f[0], 0, 10); t->ms = atoi(f[1]); t->uid = strtoull(f[2], 0, 10);
                t->plays = (uint32_t)strtoul(f[3], 0, 10); t->likes = (uint32_t)strtoul(f[4], 0, 10);
                snprintf(t->title, sizeof t->title, "%s", f[5]);
                snprintf(t->artist, sizeof t->artist, "%s", f[6]);
                snprintf(t->art, sizeof t->art, "%s", k > 7 ? f[7] : "");
                snprintf(t->wave, sizeof t->wave, "%s", k > 8 ? f[8] : "");
            }
        }
        p = e + 1;
    }
    kfree(d);
}

static void pl_path(const char *name, char *out, int cap) { snprintf(out, (size_t)cap, PLDIR "/%s.txt", name); }

static void save_pl(int i) {
    char p[FS_PATH];
    pl_path(A.pl[i].name, p, sizeof p);
    save_list(p, &A.pl[i].v.L);
}

static void load_library(void) {
    load_list(DIR "/Likes.txt", &A.likes.L);
    load_list(DIR "/History.txt", &A.hist.L);
    A.npl = 0;
    fs_ent_t *e = kmalloc(sizeof(fs_ent_t) * MAXPL);
    if (!e) return;
    int n = fs_ready() ? fs_list(PLDIR, e, MAXPL) : 0;
    for (int i = 0; i < n && A.npl < MAXPL; i++) {
        size_t l = strlen(e[i].name);
        if (e[i].dir || l < 5 || strcmp(e[i].name + l - 4, ".txt")) continue;
        pl_t *p = &A.pl[A.npl++];
        memset(p, 0, sizeof *p);
        snprintf(p->name, sizeof p->name, "%.*s", (int)(l - 4), e[i].name);
        char path[FS_PATH];
        pl_path(p->name, path, sizeof path);
        load_list(path, &p->v.L);
    }
    kfree(e);
}

typedef struct { uint8_t ver, shuffle, repeat, autoplay; uint32_t genres; } prefs_t;
static void save_prefs(void) {
    prefs_t p = { 1, (uint8_t)A.shuffle, (uint8_t)A.repeat, (uint8_t)A.autoplay, A.genres };
    keep_put("scp", &p, (int)sizeof p);
}

// ---- the API, one request at a time ----

enum { J_SEARCH, J_RELATED, J_GENRE, J_TRENDING, J_SELECT, J_PLAYLIST, J_HYDRATE, J_TOP, J_USERTRACKS, J_AUTOPLAY,
       J_CID_HOME, J_CID_JS };
typedef struct { int kind; uint64_t arg; uint32_t gen; char *url; } job_t;
#define JOBQ 24
static job_t jq[JOBQ];
static int jn;
static hget_t *api;
static int job_on;
static job_t job;
static uint32_t gen_search, gen_fy, gen_remote, gen_artist;

static void job_add(int kind, uint64_t arg, uint32_t gen, const char *url, int front) {
    if (jn == JOBQ) return;
    char *u = kmalloc(strlen(url) + 1);
    if (!u) return;
    strcpy(u, url);
    if (front) { memmove(&jq[1], &jq[0], (size_t)jn * sizeof(job_t)); jq[0] = (job_t){ kind, arg, gen, u }; }
    else jq[jn] = (job_t){ kind, arg, gen, u };
    jn++;
}

static void api_job(int kind, uint64_t arg, uint32_t gen, const char *path) {
    char u[900];
    snprintf(u, sizeof u, API "%s%cclient_id=%s&app_locale=en", path, strchr(path, '?') ? '&' : '?', A.cid);
    job_add(kind, arg, gen, u, 0);
}

static void track_url(uint64_t id, char *out, int cap) {
    snprintf(out, (size_t)cap, API "tracks/%llu?client_id=%s", (unsigned long long)id, A.cid);
}

static view_t *cur_view(void);
static void fy_assemble(void);
static void fy_shuffle_mix(void);
static void play_index(int i);

static void fill_tracks(list_t *l, const jv *coll, int under_track) {
    for (const jv *c = coll ? coll->kid : 0; c; c = c->next) {
        const jv *t = under_track ? json_get(c, "track") : c;
        if (!t || strcmp(json_s(json_get(t, "kind")), "track")) continue;
        item_t *it = lpush(l);
        if (it) item_track(it, t);
    }
}

static void got_cid_home(const char *b) {
    const char *p = b;
    int found = 0;
    char *urls[16]; int nu = 0;
    while ((p = strstr(p, "https://a-v2.sndcdn.com/assets/")) && nu < 16) {
        const char *e = p;
        while (*e && *e != '"' && *e != '\'' && *e != ' ') e++;
        if (e - p > 4 && !strncmp(e - 3, ".js", 3)) {
            char *u = kmalloc((size_t)(e - p) + 1);
            if (u) { memcpy(u, p, (size_t)(e - p)); u[e - p] = 0; urls[nu++] = u; }
        }
        p = e;
    }
    for (int i = 0; i < nu; i++) { job_add(J_CID_JS, 0, 0, urls[i], 1); kfree(urls[i]); found++; }
    if (!found) kprintf("[sc] soundcloud.com had no scripts to look in\n");
}

static int got_cid_js(const char *b) {
    const char *p = b;
    while ((p = strstr(p, "client_id"))) {
        const char *q = p + 9;
        while (*q == ' ' || *q == ':' || *q == '=') q++;
        if (*q == '"') {
            q++;
            int k = 0;
            while (k < 33 && ((q[k] >= '0' && q[k] <= '9') || (q[k] >= 'a' && q[k] <= 'z') || (q[k] >= 'A' && q[k] <= 'Z'))) k++;
            if (k == 32 && q[k] == '"') {
                snprintf(A.cid, sizeof A.cid, "%.32s", q);
                keep_put("sccid", A.cid, 32);
                kprintf("[sc] new client id from soundcloud.com\n");
                return 1;
            }
        }
        p += 9;
    }
    return 0;
}

static void cid_refresh(void) {
    for (int i = 0; i < jn; i++) if (jq[i].kind == J_CID_HOME || jq[i].kind == J_CID_JS) return;
    if (job_on && (job.kind == J_CID_HOME || job.kind == J_CID_JS)) return;
    job_add(J_CID_HOME, 0, 0, "https://soundcloud.com/", 1);
}

static void fix_cid(char *url) {
    char *p = strstr(url, "client_id=");
    if (p && strlen(p + 10) >= 32) memcpy(p + 10, A.cid, 32);
}

static void job_done(void) {
    int st = hget_status(api);
    uint32_t n;
    char *b = (char *)hget_body(api, &n);
    if (job.kind == J_CID_HOME) { if (st == 200) got_cid_home(b); return; }
    if (job.kind == J_CID_JS) {
        if (st == 200 && got_cid_js(b)) {
            int k = 0;
            for (int i = 0; i < jn; i++) {
                if (jq[i].kind == J_CID_JS) { kfree(jq[i].url); continue; }
                fix_cid(jq[i].url);
                jq[k++] = jq[i];
            }
            jn = k;
            A.cid_retry = 0;
        }
        return;
    }
    if ((st == 401 || st == 403) && A.cid_retry < 2) {
        A.cid_retry++;
        job_add(job.kind, job.arg, job.gen, job.url, 1);
        cid_refresh();
        return;
    }
    jarena *ar = 0;
    jv *root = st == 200 ? json_parse(b, (int)n, &ar) : 0;
    const jv *coll = json_get(root, "collection");
    view_t *v = 0;
    switch (job.kind) {
    case J_SEARCH:
        if (job.gen != gen_search) break;
        v = &A.search[job.arg];
        v->busy = 0;
        if (!root) { snprintf(v->err, sizeof v->err, "The search didn't work (%d)", st); break; }
        for (const jv *c = coll ? coll->kid : 0; c; c = c->next) {
            const char *k = json_s(json_get(c, "kind"));
            item_t *it;
            if (!strcmp(k, "track") && job.arg == 0) { if ((it = lpush(&v->L))) item_track(it, c); }
            else if (!strcmp(k, "playlist") && job.arg == 1) { if ((it = lpush(&v->L))) item_playlist(it, c); }
            else if (!strcmp(k, "user") && job.arg == 2) { if ((it = lpush(&v->L))) item_user(it, c); }
        }
        if (!v->L.n) snprintf(v->err, sizeof v->err, "Nothing found.");
        break;
    case J_RELATED: case J_GENRE: case J_TRENDING: case J_SELECT:
        if (job.gen != gen_fy) break;
        if (root) {
            if (job.kind == J_TRENDING) fill_tracks(&A.trend, coll, 1);
            else if (job.kind == J_SELECT) {
                for (const jv *s = coll ? coll->kid : 0; s; s = s->next)
                    for (const jv *p = json_get(json_get(s, "items"), "collection") ? json_get(json_get(s, "items"), "collection")->kid : 0;
                         p; p = p->next) {
                        if (strcmp(json_s(json_get(p, "kind")), "playlist") || A.cur.n >= 18) continue;
                        item_t *it = lpush(&A.cur);
                        if (it) item_playlist(it, p);
                    }
            } else fill_tracks(&A.mix, coll, 0);
        }
        if (A.fy_pending) A.fy_pending--;
        if (!A.fy_pending) fy_shuffle_mix();
        fy_assemble();
        break;
    case J_PLAYLIST:
        if (job.gen != gen_remote) break;
        v = &A.remote;
        v->busy = 0;
        if (!root) { snprintf(v->err, sizeof v->err, "The playlist didn't load (%d)", st); break; }
        {
            char by[64];
            cp(v->title, sizeof v->title, json_s(json_get(root, "title")));
            cp(by, sizeof by, json_s(json_path(root, "user.username")));
            int cnt = (int)json_i(json_get(root, "track_count"));
            snprintf(v->sub, sizeof v->sub, "Playlist by %s  \xB7  %d tracks", by, cnt);
            char ids[600]; int o = 0, k = 0;
            for (const jv *t = json_get(root, "tracks") ? json_get(root, "tracks")->kid : 0; t; t = t->next) {
                item_t *it = lpush(&v->L);
                if (!it) break;
                item_track(it, t);
                if (!it->title[0]) {
                    o += snprintf(ids + o, sizeof ids - (size_t)o, "%s%llu", k ? "%2C" : "", (unsigned long long)it->id);
                    if (++k == 40 || o > 520) {
                        char path[700]; snprintf(path, sizeof path, "tracks?ids=%s", ids);
                        api_job(J_HYDRATE, 0, gen_remote, path);
                        o = 0; k = 0;
                    }
                }
            }
            if (k) { char path[700]; snprintf(path, sizeof path, "tracks?ids=%s", ids); api_job(J_HYDRATE, 0, gen_remote, path); }
        }
        break;
    case J_HYDRATE:
        if (job.gen != gen_remote || !root) break;
        for (const jv *t = root->t == J_ARR ? root->kid : 0; t; t = t->next) {
            int i = lfind(&A.remote.L, (uint64_t)json_i(json_get(t, "id")), K_TRACK);
            if (i >= 0) item_track(&A.remote.L.v[i], t);
        }
        break;
    case J_TOP: case J_USERTRACKS:
        if (job.gen != gen_artist) break;
        v = &A.artist;
        v->busy = 0;
        if (!root) { snprintf(v->err, sizeof v->err, "The artist's tracks didn't load (%d)", st); break; }
        head(&v->L, job.kind == J_TOP ? "Popular" : "Latest", 0);
        fill_tracks(&v->L, coll, 0);
        if (v->L.n && v->L.v[v->L.n - 1].kind == K_HEAD) v->L.n--;
        break;
    case J_AUTOPLAY:
        if (root) {
            int added = 0;
            for (const jv *c = coll ? coll->kid : 0; c && added < 15; c = c->next) {
                item_t t;
                item_track(&t, c);
                if (t.blocked || lfind(&A.queue.L, t.id, K_TRACK) >= 0) continue;
                int recent = lfind(&A.hist.L, t.id, K_TRACK);
                if (recent >= 0 && recent < 30) continue;
                item_t *it = lpush(&A.queue.L);
                if (it) { *it = t; added++; }
            }
            if (added && A.qi + 1 < A.queue.L.n) play_index(A.qi + 1);
        }
        break;
    }
    json_free(ar);
}

static void jobs_poll(int budget) {
    if (!api) api = hget_new(8u << 20);
    if (!api) return;
    if (!job_on) {
        if (!jn) return;
        job = jq[0];
        memmove(&jq[0], &jq[1], (size_t)(jn - 1) * sizeof(job_t));
        jn--;
        job_on = 1;
        hget_start(api, job.url);
    }
    int r = hget_poll(api, budget);
    if (r == HG_RUNNING) return;
    if (r == HG_DONE) job_done();
    else {
        kprintf("[sc] request failed: %s\n", hget_error(api));
        view_t *v = job.kind == J_SEARCH ? &A.search[job.arg] : job.kind == J_PLAYLIST ? &A.remote :
                    (job.kind == J_TOP || job.kind == J_USERTRACKS) ? &A.artist : 0;
        if (v) { v->busy = 0; snprintf(v->err, sizeof v->err, "SoundCloud can't be reached: %s", hget_error(api)); }
        if (job.kind >= J_RELATED && job.kind <= J_SELECT && A.fy_pending) { A.fy_pending--; fy_assemble(); }
    }
    kfree(job.url);
    job_on = 0;
    shell_request_frame();
}

// ---- artwork and waveforms ----

#define NIMG 80
typedef struct { uint32_t hash; int st, w, h; uint32_t *px; uint64_t used; } img_t;
static img_t imgs[NIMG];
static hget_t *imgh;
static int img_busy = -1;
static char img_url[260];

static uint32_t hash(const char *s) { uint32_t h = 2166136261u; while (*s) h = (h ^ (uint8_t)*s++) * 16777619u; return h; }

static void art_size(const char *art, const char *size, char *out, int cap) {
    const char *l = strstr(art, "-large.");
    if (!l) { snprintf(out, (size_t)cap, "%s", art); return; }
    snprintf(out, (size_t)cap, "%.*s-%s%s", (int)(l - art), art, size, l + 6);
}

static img_t *img_get(const char *art, int big) {
    if (!art[0]) return 0;
    char u[260];
    art_size(art, big ? "t300x300" : "large", u, sizeof u);
    uint32_t h = hash(u);
    img_t *free_one = 0, *old = 0;
    for (int i = 0; i < NIMG; i++) {
        img_t *m = &imgs[i];
        if (m->st && m->hash == h) { m->used = now_ms(); return m->st == 2 ? m : 0; }
        if (!m->st && !free_one) free_one = m;
        if (m->st == 2 && (!old || m->used < old->used)) old = m;
    }
    if (img_busy >= 0) return 0;
    img_t *m = free_one ? free_one : old;
    if (!m) return 0;
    if (m->px) kfree(m->px);
    memset(m, 0, sizeof *m);
    m->hash = h; m->st = 1; m->used = now_ms();
    img_busy = (int)(m - imgs);
    snprintf(img_url, sizeof img_url, "%s", u);
    if (!imgh) imgh = hget_new(2u << 20);
    if (!imgh || hget_start(imgh, img_url) < 0) { m->st = 3; img_busy = -1; }
    return 0;
}

static void wave_fetch(void) {
    if (!A.have_now || A.wave_id == A.now.id || img_busy >= 0 || !A.now.wave[0]) return;
    A.wave_id = A.now.id;
    A.nwave = 0;
    char u[160];
    snprintf(u, sizeof u, "%s", A.now.wave);
    char *png = strstr(u, ".png");
    if (png) strcpy(png, ".json");
    if (!imgh) imgh = hget_new(2u << 20);
    if (!imgh || hget_start(imgh, u) < 0) return;
    A.wave_state = 1;
    img_busy = NIMG;
}

static void imgs_poll(int budget) {
    if (img_busy < 0 || !imgh) return;
    int r = hget_poll(imgh, budget);
    if (r == HG_RUNNING) return;
    uint32_t n;
    uint8_t *b = hget_body(imgh, &n);
    if (img_busy == NIMG) {
        A.wave_state = 0;
        jarena *ar = 0;
        jv *root = r == HG_DONE && hget_status(imgh) == 200 ? json_parse((char *)b, (int)n, &ar) : 0;
        const jv *s = json_get(root, "samples");
        int cnt = 0, hmax = (int)json_i(json_get(root, "height"));
        for (const jv *k = s ? s->kid : 0; k; k = k->next) cnt++;
        if (cnt && hmax > 0) {
            int nb = (int)sizeof A.wave, i = 0, peak[240] = { 0 };
            for (const jv *k = s->kid; k; k = k->next, i++) {
                int bkt = i * nb / cnt, v = (int)json_i(k);
                if (v > peak[bkt]) peak[bkt] = v;
            }
            for (int j = 0; j < nb; j++) A.wave[j] = (uint8_t)(peak[j] * 255 / hmax);
            A.nwave = nb;
        }
        json_free(ar);
    } else {
        img_t *m = &imgs[img_busy];
        image_t *im = r == HG_DONE && hget_status(imgh) == 200 && n ? image_decode_upto(b, n, strstr(img_url, "t300") ? 300 : 100) : 0;
        if (im && im->px) {
            m->px = kmalloc((size_t)im->w * im->h * 4);
            if (m->px) { memcpy(m->px, im->px, (size_t)im->w * im->h * 4); m->w = im->w; m->h = im->h; m->st = 2; }
            else m->st = 3;
        } else m->st = 3;
        if (im) image_free(im);
    }
    img_busy = -1;
    shell_request_frame();
}

// ---- playing ----

static void hist_add(const item_t *t) {
    int i = lfind(&A.hist.L, t->id, K_TRACK);
    if (i >= 0) ldel(&A.hist.L, i);
    linsert_front(&A.hist.L, t);
    if (A.hist.L.n > 200) A.hist.L.n = 200;
    save_list(DIR "/History.txt", &A.hist.L);
}

static void make_order(void) {
    if (A.order) kfree(A.order);
    A.order = 0; A.norder = 0;
    if (!A.shuffle || !A.queue.L.n) return;
    A.order = kmalloc((size_t)A.queue.L.n * sizeof(int));
    if (!A.order) return;
    A.norder = A.queue.L.n;
    for (int i = 0; i < A.norder; i++) A.order[i] = i;
    for (int i = A.norder - 1; i > 0; i--) { int j = (int)(mini_rand() % (uint32_t)(i + 1)), t = A.order[i]; A.order[i] = A.order[j]; A.order[j] = t; }
    for (int i = 0; i < A.norder; i++) if (A.order[i] == A.qi) { int t = A.order[0]; A.order[0] = A.order[i]; A.order[i] = t; break; }
}

static void start_track(const item_t *t, int start_ms) {
    char u[200];
    track_url(t->id, u, sizeof u);
    A.now = *t;
    A.have_now = 1;
    A.err_at = 0;
    music_open(u, t->ms, start_ms, 0);
    hist_add(t);
    kprintf("[sc] playing %llu: %s - %s\n", (unsigned long long)t->id, t->artist, t->title);
}

static void play_index(int i) {
    if (i < 0 || i >= A.queue.L.n) return;
    A.qi = i;
    start_track(&A.queue.L.v[i], 0);
}

static void play_list(const list_t *l, int from) {
    lclear(&A.queue.L);
    int qi = 0;
    for (int i = 0; i < l->n; i++) {
        if (l->v[i].kind != K_TRACK || !l->v[i].title[0]) continue;
        if (i == from) qi = A.queue.L.n;
        item_t *it = lpush(&A.queue.L);
        if (it) *it = l->v[i];
    }
    if (!A.queue.L.n) return;
    A.qi = qi;
    make_order();
    play_index(qi);
}

static int order_pos(void) {
    for (int i = 0; i < A.norder; i++) if (A.order[i] == A.qi) return i;
    return -1;
}

static void next_track(int user) {
    if (!A.queue.L.n) return;
    if (A.repeat == REP_ONE && !user) { music_seek_ms(0); music_resume(); return; }
    int nx;
    if (A.shuffle && A.order && A.norder == A.queue.L.n) {
        int p = order_pos() + 1;
        if (p >= A.norder) { if (A.repeat != REP_ALL && !user) p = -1; else { make_order(); p = 1 % A.norder; } }
        nx = p >= 0 ? A.order[p] : -1;
    } else {
        nx = A.qi + 1;
        if (nx >= A.queue.L.n) nx = A.repeat == REP_ALL ? 0 : -1;
    }
    if (nx >= 0) { play_index(nx); return; }
    if (A.autoplay && A.have_now) {
        char p[80];
        snprintf(p, sizeof p, "tracks/%llu/related?limit=20", (unsigned long long)A.now.id);
        api_job(J_AUTOPLAY, 0, 0, p);
        shell_toast("Autoplay", "More like this is coming up");
    }
}

static void prev_track(void) {
    if (music_pos_ms() > 3000 || !A.queue.L.n) { music_seek_ms(0); return; }
    int pv;
    if (A.shuffle && A.order && A.norder == A.queue.L.n) { int p = order_pos() - 1; pv = p >= 0 ? A.order[p] : A.qi; }
    else pv = A.qi > 0 ? A.qi - 1 : A.qi;
    play_index(pv);
}

static void toggle_like(const item_t *t) {
    if (!t || t->kind != K_TRACK || !t->id) return;
    int i = lfind(&A.likes.L, t->id, K_TRACK);
    if (i >= 0) { ldel(&A.likes.L, i); shell_toast("Removed from Likes", t->title); }
    else { linsert_front(&A.likes.L, t); shell_toast("Liked", t->title); }
    save_list(DIR "/Likes.txt", &A.likes.L);
}

static int liked(uint64_t id) { return lfind(&A.likes.L, id, K_TRACK) >= 0; }

static void queue_next(const item_t *t) {
    if (!t || t->kind != K_TRACK || !t->title[0]) return;
    if (!A.queue.L.n) { list_t one = { (item_t *)t, 1, 1 }; play_list(&one, 0); return; }
    item_t *it = lpush(&A.queue.L);
    if (!it) return;
    int at = A.qi + 1;
    memmove(&A.queue.L.v[at + 1], &A.queue.L.v[at], (size_t)(A.queue.L.n - 1 - at) * sizeof(item_t));
    A.queue.L.v[at] = *t;
    make_order();
    shell_toast("Playing next", t->title);
}

// ---- For you ----

static void fy_assemble(void) {
    view_t *v = &A.foryou;
    lclear(&v->L);
    v->busy = A.fy_pending > 0;
    int seeds = A.likes.L.n + A.hist.L.n > 0;
    if (A.mix.n) {
        head(&v->L, "Your mix", seeds ? "From what you play and like" : "From the genres you picked");
        int put = 0;
        for (int i = 0; i < A.mix.n && put < 40; i++) {
            item_t *t = &A.mix.v[i];
            if (t->blocked || lfind(&v->L, t->id, K_TRACK) >= 0) continue;
            int h = lfind(&A.hist.L, t->id, K_TRACK);
            if (h >= 0 && h < 40) continue;
            item_t *it = lpush(&v->L);
            if (it) { *it = *t; put++; }
        }
    }
    if (A.trend.n) {
        head(&v->L, "Trending on SoundCloud", 0);
        for (int i = 0; i < A.trend.n && i < 20; i++) { item_t *it = lpush(&v->L); if (it) *it = A.trend.v[i]; }
    }
    if (A.cur.n) {
        head(&v->L, "Playlists picked by SoundCloud", 0);
        for (int i = 0; i < A.cur.n; i++) { item_t *it = lpush(&v->L); if (it) *it = A.cur.v[i]; }
    }
    head(&v->L, "Tune your mix", "Pick genres, then press F to mix again");
    for (int g = 0; g < NGENRE; g++) {
        item_t *it = lpush(&v->L);
        if (!it) break;
        it->kind = K_GENRE; it->id = (uint64_t)g; it->on = (uint8_t)((A.genres >> g) & 1);
        snprintf(it->title, sizeof it->title, "%s", genres[g]);
    }
    if (v->sel >= v->L.n) v->sel = 0;
    while (v->sel < v->L.n - 1 && v->L.v[v->sel].kind == K_HEAD) v->sel++;
}

static void fy_shuffle_mix(void) {
    for (int i = A.mix.n - 1; i > 0; i--) {
        int j = (int)(mini_rand() % (uint32_t)(i + 1));
        item_t t = A.mix.v[i]; A.mix.v[i] = A.mix.v[j]; A.mix.v[j] = t;
    }
}

static void fy_build(void) {
    gen_fy++;
    lclear(&A.mix); lclear(&A.trend); lclear(&A.cur);
    A.fy_pending = 0;
    uint64_t seed[6]; int ns = 0;
    for (int i = 0; i < A.likes.L.n && ns < 3; i++) seed[ns++] = A.likes.L.v[i].id;
    for (int i = 0; i < A.hist.L.n && ns < 6; i++) {
        int dup = 0;
        for (int k = 0; k < ns; k++) if (seed[k] == A.hist.L.v[i].id) dup = 1;
        if (!dup) seed[ns++] = A.hist.L.v[i].id;
    }
    char p[200];
    for (int i = 0; i < ns; i++) {
        snprintf(p, sizeof p, "tracks/%llu/related?limit=12", (unsigned long long)seed[i]);
        api_job(J_RELATED, seed[i], gen_fy, p);
        A.fy_pending++;
    }
    int picked = 0;
    for (int g = 0; g < NGENRE && picked < (ns ? 2 : 4); g++) {
        if (!((A.genres >> g) & 1)) continue;
        char q[64];
        url_encode(genres[g], q, sizeof q);
        snprintf(p, sizeof p, "search/tracks?q=%s&limit=12", q);
        api_job(J_GENRE, (uint64_t)g, gen_fy, p);
        A.fy_pending++; picked++;
    }
    api_job(J_TRENDING, 0, gen_fy, "charts?kind=trending&genre=soundcloud%3Agenres%3Aall-music&limit=25");
    api_job(J_SELECT, 0, gen_fy, "mixed-selections?limit=10");
    A.fy_pending += 2;
    A.fy_at = now_ms();
    fy_assemble();
}

// ---- views ----

static view_t *view_of(int v) {
    switch (v) {
    case V_FORYOU: return &A.foryou;
    case V_SEARCH: return &A.search[A.stab];
    case V_LIKES: return &A.likes;
    case V_HISTORY: return &A.hist;
    case V_QUEUE: return &A.queue;
    case V_PL: return A.plv < A.npl ? &A.pl[A.plv].v : &A.likes;
    case V_REMOTE: return &A.remote;
    case V_ARTIST: return &A.artist;
    }
    return 0;
}
static view_t *cur_view(void) { return view_of(A.view); }

static void go(int v) {
    if (A.view == v && v != V_PL) return;
    if ((v == V_REMOTE || v == V_ARTIST || v == V_NOW) && A.nback < 8) A.back[A.nback++] = A.view | (A.plv << 8);
    else if (v != V_REMOTE && v != V_ARTIST && v != V_NOW) A.nback = 0;
    A.view = v;
    A.confirm_del = 0;
    if (v == V_FORYOU && !A.foryou.L.n) fy_build();
    if (v == V_QUEUE) A.queue.sel = A.qi;
}

static int go_back(void) {
    if (!A.nback) return 0;
    int b = A.back[--A.nback];
    A.view = b & 0xFF; A.plv = b >> 8;
    return 1;
}

static void open_remote(const item_t *p) {
    gen_remote++;
    view_t *v = &A.remote;
    lclear(&v->L);
    v->sel = v->top = 0; v->err[0] = 0; v->busy = 1; v->id = p->id;
    snprintf(v->title, sizeof v->title, "%s", p->title);
    snprintf(v->sub, sizeof v->sub, "Playlist by %s", p->artist);
    char path[64];
    snprintf(path, sizeof path, "playlists/%llu", (unsigned long long)p->id);
    api_job(J_PLAYLIST, p->id, gen_remote, path);
    go(V_REMOTE);
}

static void open_artist(uint64_t uid, const char *name, const char *sub) {
    gen_artist++;
    view_t *v = &A.artist;
    lclear(&v->L);
    v->sel = v->top = 0; v->err[0] = 0; v->busy = 1; v->id = uid;
    snprintf(v->title, sizeof v->title, "%s", name);
    snprintf(v->sub, sizeof v->sub, "%s", sub ? sub : "");
    char path[80];
    snprintf(path, sizeof path, "users/%llu/toptracks?limit=20", (unsigned long long)uid);
    api_job(J_TOP, uid, gen_artist, path);
    snprintf(path, sizeof path, "users/%llu/tracks?limit=40", (unsigned long long)uid);
    api_job(J_USERTRACKS, uid, gen_artist, path);
    go(V_ARTIST);
}

static void run_search(void) {
    if (!A.query[0]) return;
    gen_search++;
    char q[300], p[400];
    url_encode(A.query, q, sizeof q);
    static const char *const what[3] = { "tracks", "playlists", "users" };
    for (int t = 0; t < 3; t++) {
        view_t *v = &A.search[t];
        lclear(&v->L);
        v->sel = v->top = 0; v->err[0] = 0; v->busy = 1;
        snprintf(p, sizeof p, "search/%s?q=%s&limit=%d", what[t], q, t ? 25 : 40);
        api_job(J_SEARCH, (uint64_t)t, gen_search, p);
    }
    A.focus = F_LIST;
}

static int new_playlist(const char *name, const item_t *first) {
    char clean[64]; int k = 0;
    for (const char *p = name; *p && k < 60; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 32 || strchr("\\/:*?\"<>|", c)) continue;
        clean[k++] = (char)c;
    }
    while (k && clean[k - 1] == ' ') k--;
    clean[k] = 0;
    if (!k || A.npl >= MAXPL) return -1;
    for (int i = 0; i < A.npl; i++) if (!strcasecmp(A.pl[i].name, clean)) return i;
    pl_t *p = &A.pl[A.npl];
    memset(p, 0, sizeof *p);
    snprintf(p->name, sizeof p->name, "%s", clean);
    if (first) { item_t *it = lpush(&p->v.L); if (it) *it = *first; }
    save_pl(A.npl);
    return A.npl++;
}

static void add_to_pl(int i, const item_t *t) {
    if (i < 0 || i >= A.npl || !t || t->kind != K_TRACK) return;
    if (lfind(&A.pl[i].v.L, t->id, K_TRACK) >= 0) { shell_toast("Already there", A.pl[i].name); return; }
    item_t *it = lpush(&A.pl[i].v.L);
    if (!it) return;
    *it = *t;
    save_pl(i);
    char b[96]; snprintf(b, sizeof b, "Added to %s", A.pl[i].name);
    shell_toast(b, t->title);
}

static void delete_playlist(int i) {
    if (i < 0 || i >= A.npl) return;
    char p[FS_PATH];
    pl_path(A.pl[i].name, p, sizeof p);
    fs_remove(p);
    if (A.pl[i].v.L.v) kfree(A.pl[i].v.L.v);
    memmove(&A.pl[i], &A.pl[i + 1], (size_t)(A.npl - i - 1) * sizeof(pl_t));
    A.npl--;
    A.view = V_LIKES;
}

static void rename_playlist(int i, const char *name) {
    if (i < 0 || i >= A.npl || !name[0]) return;
    char from[FS_PATH], to[FS_PATH], old[64];
    snprintf(old, sizeof old, "%s", A.pl[i].name);
    pl_path(old, from, sizeof from);
    snprintf(A.pl[i].name, sizeof A.pl[i].name, "%s", name);
    pl_path(A.pl[i].name, to, sizeof to);
    if (fs_rename(from, to)) save_pl(i);
}

static void save_remote_as_pl(void) {
    if (!A.remote.L.n) return;
    int i = new_playlist(A.remote.title, 0);
    if (i < 0) return;
    for (int k = 0; k < A.remote.L.n; k++)
        if (A.remote.L.v[k].kind == K_TRACK && A.remote.L.v[k].title[0] && lfind(&A.pl[i].v.L, A.remote.L.v[k].id, K_TRACK) < 0) {
            item_t *it = lpush(&A.pl[i].v.L);
            if (it) *it = A.remote.L.v[k];
        }
    save_pl(i);
    shell_toast("Saved to your playlists", A.pl[i].name);
}

// ---- init ----

static void init_once(void) {
    if (A.inited) return;
    A.inited = 1;
    if (keep_get("sccid", A.cid, 32) == 32) A.cid[32] = 0;
    else snprintf(A.cid, sizeof A.cid, "%s", SEED_CID);
    prefs_t p;
    A.autoplay = 1;
    if (keep_get("scp", &p, (int)sizeof p) == (int)sizeof p && p.ver == 1) {
        A.shuffle = p.shuffle; A.repeat = p.repeat % 3; A.autoplay = p.autoplay; A.genres = p.genres;
    }
    snprintf(A.foryou.title, sizeof A.foryou.title, "For you");
    snprintf(A.likes.title, sizeof A.likes.title, "Likes");
    snprintf(A.hist.title, sizeof A.hist.title, "Recently played");
    snprintf(A.queue.title, sizeof A.queue.title, "Queue");
    load_library();
    A.view = V_FORYOU;
    A.focus = F_LIST;
    fy_build();
}

// ---- keys ----

static const item_t *selected(void) {
    view_t *v = cur_view();
    if (A.view == V_NOW || !v || v->sel < 0 || v->sel >= v->L.n) return A.have_now ? &A.now : 0;
    return &v->L.v[v->sel];
}

static int side_count(void) { return 5 + A.npl + 1; }
static void side_go(int i) {
    if (i < 5) go(i == 0 ? V_FORYOU : i == 1 ? V_SEARCH : i == 2 ? V_LIKES : i == 3 ? V_HISTORY : V_QUEUE);
    else if (i < 5 + A.npl) { A.plv = i - 5; go(V_PL); }
    if (i == 1 && !A.query[0]) A.focus = F_INPUT;
}
static int side_index(void) {
    switch (A.view) {
    case V_FORYOU: return 0;
    case V_SEARCH: return 1;
    case V_LIKES: return 2;
    case V_HISTORY: return 3;
    case V_QUEUE: return 4;
    case V_PL: return 5 + A.plv;
    }
    return -1;
}

static void activate(void) {
    view_t *v = cur_view();
    if (!v || v->sel < 0 || v->sel >= v->L.n) return;
    item_t *it = &v->L.v[v->sel];
    switch (it->kind) {
    case K_TRACK:
        if (!it->title[0]) return;
        if (A.view == V_QUEUE) { play_index(v->sel); return; }
        play_list(&v->L, v->sel);
        break;
    case K_PLAYLIST: open_remote(it); break;
    case K_USER: {
        char sub[96];
        snprintf(sub, sizeof sub, "%u followers  \xB7  %u tracks", it->count, it->likes);
        open_artist(it->id, it->title, sub);
        break;
    }
    case K_GENRE:
        A.genres ^= 1u << it->id;
        it->on = !it->on;
        save_prefs();
        break;
    }
}

static void move_sel(view_t *v, int d) {
    if (!v || !v->L.n) return;
    int s = v->sel + d;
    if (s < 0) s = 0;
    if (s >= v->L.n) s = v->L.n - 1;
    while (s > 0 && s < v->L.n - 1 && v->L.v[s].kind == K_HEAD) s += d > 0 ? 1 : -1;
    if (v->L.v[s].kind == K_HEAD && s + 1 < v->L.n) s++;
    v->sel = s;
}

static void vol(int d) {
    sound_set_volume(sound_volume() + d);
    char b[32]; snprintf(b, sizeof b, "%d%%", sound_volume());
    shell_toast("Volume", b);
}

static void edit_input(const input_ev_t *e, char *buf, int cap) {
    int n = (int)strlen(buf);
    if (e->key == KEY_BACKSPACE && n) buf[n - 1] = 0;
    else if (e->key == KEY_CHAR && e->ch >= 32 && n < cap - 1 && !(e->mods & MOD_CTRL)) {
        int c = e->ch < 128 ? (int)e->ch : uni_to_cp1252((uint32_t)e->ch);
        if (c > 0) { buf[n] = (char)c; buf[n + 1] = 0; }
    }
}

static void sc_key(const input_ev_t *e) {
    if (e->type != EV_KEY) return;
    int ctrl = e->mods & MOD_CTRL, shift = e->mods & MOD_SHIFT, alt = e->mods & MOD_ALT;
    view_t *v = cur_view();

    if (A.picker) {
        int n = A.npl + 1;
        if (e->key == KEY_UP && A.psel > 0) A.psel--;
        else if (e->key == KEY_DOWN && A.psel < n - 1) A.psel++;
        else if (e->key == KEY_ENTER) {
            if (A.psel == A.npl) { A.picker = 0; A.naming = 1; A.input[0] = 0; return; }
            add_to_pl(A.psel, &A.pick);
            A.picker = 0;
        }
        return;
    }
    if (A.naming || A.renaming) {
        if (e->key == KEY_ENTER) {
            if (A.renaming) rename_playlist(A.plv, A.input);
            else {
                int i = new_playlist(A.input, A.pick.id ? &A.pick : 0);
                if (i >= 0) { A.plv = i; go(V_PL); }
            }
            A.naming = A.renaming = 0;
            memset(&A.pick, 0, sizeof A.pick);
        } else edit_input(e, A.input, 60);
        return;
    }
    if (A.focus == F_INPUT && A.view == V_SEARCH) {
        if (e->key == KEY_ENTER) { run_search(); return; }
        if (e->key == KEY_DOWN && v && v->L.n) { A.focus = F_LIST; return; }
        if (e->key == KEY_TAB) { A.stab = (A.stab + (shift ? 2 : 1)) % 3; return; }
        if (e->key == KEY_LEFT && !A.query[0]) { A.focus = F_SIDE; return; }
        if (e->key == KEY_CHAR || e->key == KEY_BACKSPACE) { edit_input(e, A.query, (int)sizeof A.query); return; }
    }

    if (e->key == KEY_CHAR && ctrl && (e->ch == 'f' || e->ch == 'F')) { go(V_SEARCH); A.focus = F_INPUT; return; }
    if (e->key == KEY_RIGHT && ctrl) { next_track(1); return; }
    if (e->key == KEY_LEFT && ctrl) { prev_track(); return; }
    if (e->key == KEY_RIGHT && shift) { music_seek_ms(music_pos_ms() + 10000); return; }
    if (e->key == KEY_LEFT && shift) { music_seek_ms(music_pos_ms() - 10000); return; }

    if (A.view == V_NOW) {
        switch (e->key) {
        case KEY_LEFT: music_seek_ms(music_pos_ms() - 5000); return;
        case KEY_RIGHT: music_seek_ms(music_pos_ms() + 5000); return;
        case KEY_UP: vol(5); return;
        case KEY_DOWN: vol(-5); return;
        case KEY_ENTER: music_toggle(); return;
        }
    }

    if (e->key == KEY_CHAR && !ctrl && !alt) {
        switch (e->ch) {
        case ' ': music_toggle(); return;
        case 'n': case '>': next_track(1); return;
        case 'p': case '<': prev_track(); return;
        case ']': music_seek_ms(music_pos_ms() + 10000); return;
        case '[': music_seek_ms(music_pos_ms() - 10000); return;
        case '+': case '=': vol(5); return;
        case '-': case '_': vol(-5); return;
        case 'm': sound_set_mute(!sound_muted()); shell_toast(sound_muted() ? "Muted" : "Sound on", ""); return;
        case 's': A.shuffle = !A.shuffle; make_order(); save_prefs(); shell_toast(A.shuffle ? "Shuffle on" : "Shuffle off", ""); return;
        case 'r': A.repeat = (A.repeat + 1) % 3; save_prefs();
                  shell_toast(A.repeat == REP_ALL ? "Repeat all" : A.repeat == REP_ONE ? "Repeat this one" : "Repeat off", ""); return;
        case 'o': A.autoplay = !A.autoplay; save_prefs(); shell_toast(A.autoplay ? "Autoplay on" : "Autoplay off", "Related tracks after the queue"); return;
        case 'l': toggle_like(selected()); return;
        case 'a': {
            const item_t *t = selected();
            if (!t || t->kind != K_TRACK || !t->title[0]) return;
            A.pick = *t; A.picker = 1; A.psel = 0;
            return;
        }
        case 'q': queue_next(selected()); return;
        case 'v': if (A.view == V_NOW) go_back(); else if (A.have_now) go(V_NOW); return;
        case '/': go(V_SEARCH); A.focus = F_INPUT; return;
        case 'f': case 'F': if (A.view == V_FORYOU) fy_build(); else go(V_FORYOU); return;
        case 'g': {
            const item_t *t = selected();
            if (t && t->kind == K_TRACK && t->uid) open_artist(t->uid, t->artist, "");
            return;
        }
        case 'N': A.naming = 1; A.input[0] = 0; memset(&A.pick, 0, sizeof A.pick); return;
        case 'S': if (A.view == V_REMOTE) save_remote_as_pl(); return;
        }
    }
    if (e->key == KEY_F2 && A.view == V_PL) { A.renaming = 1; snprintf(A.input, sizeof A.input, "%s", A.pl[A.plv].name); return; }

    if (A.view == V_NOW) return;
    if (A.focus == F_SIDE) {
        int n = side_count(), i = side_index();
        if (i < 0) i = 0;
        if (e->key == KEY_UP && i > 0) side_go(i - 1);
        else if (e->key == KEY_DOWN && i < n - 1) {
            if (i + 1 == n - 1) { A.naming = 1; A.input[0] = 0; memset(&A.pick, 0, sizeof A.pick); }
            else side_go(i + 1);
        } else if (e->key == KEY_RIGHT || e->key == KEY_ENTER || e->key == KEY_TAB) A.focus = A.view == V_SEARCH && !A.query[0] ? F_INPUT : F_LIST;
        return;
    }
    switch (e->key) {
    case KEY_UP:
        if (alt && (A.view == V_PL || A.view == V_QUEUE) && v->sel > 0) {
            item_t t = v->L.v[v->sel]; v->L.v[v->sel] = v->L.v[v->sel - 1]; v->L.v[v->sel - 1] = t;
            if (A.view == V_QUEUE) { if (A.qi == v->sel) A.qi--; else if (A.qi == v->sel - 1) A.qi++; make_order(); }
            v->sel--;
            if (A.view == V_PL) save_pl(A.plv);
        } else if (A.view == V_SEARCH && v->sel <= 0) A.focus = F_INPUT;
        else move_sel(v, -1);
        break;
    case KEY_DOWN:
        if (alt && (A.view == V_PL || A.view == V_QUEUE) && v->sel + 1 < v->L.n) {
            item_t t = v->L.v[v->sel]; v->L.v[v->sel] = v->L.v[v->sel + 1]; v->L.v[v->sel + 1] = t;
            if (A.view == V_QUEUE) { if (A.qi == v->sel) A.qi++; else if (A.qi == v->sel + 1) A.qi--; make_order(); }
            v->sel++;
            if (A.view == V_PL) save_pl(A.plv);
        } else move_sel(v, 1);
        break;
    case KEY_PGUP: move_sel(v, -8); break;
    case KEY_PGDN: move_sel(v, 8); break;
    case KEY_HOME: if (v) v->sel = 0; move_sel(v, 0); break;
    case KEY_END: if (v && v->L.n) v->sel = v->L.n - 1; break;
    case KEY_LEFT: A.focus = F_SIDE; break;
    case KEY_TAB:
        if (A.view == V_SEARCH) A.stab = (A.stab + (shift ? 2 : 1)) % 3;
        else A.focus = F_SIDE;
        break;
    case KEY_ENTER: activate(); break;
    case KEY_DELETE: case KEY_BACKSPACE:
        if (A.view == V_PL && ctrl) {
            if (A.confirm_del) { delete_playlist(A.plv); A.confirm_del = 0; }
            else A.confirm_del = 1;
        } else if (A.view == V_PL && v->sel < v->L.n) { ldel(&v->L, v->sel); save_pl(A.plv); if (v->sel >= v->L.n && v->sel) v->sel--; }
        else if (A.view == V_QUEUE && v->sel < v->L.n && v->sel != A.qi) {
            if (v->sel < A.qi) A.qi--;
            ldel(&v->L, v->sel); make_order();
            if (v->sel >= v->L.n && v->sel) v->sel--;
        } else if (A.view == V_LIKES && v->sel < v->L.n) toggle_like(&v->L.v[v->sel]);
        else if (A.view == V_HISTORY && v->sel < v->L.n) { ldel(&v->L, v->sel); save_list(DIR "/History.txt", &v->L); }
        break;
    }
}

static int sc_esc(void) {
    if (A.picker) { A.picker = 0; return 1; }
    if (A.naming || A.renaming) { A.naming = A.renaming = 0; return 1; }
    if (A.confirm_del) { A.confirm_del = 0; return 1; }
    if (A.focus == F_INPUT && A.view == V_SEARCH && A.query[0]) { A.query[0] = 0; return 1; }
    if (go_back()) return 1;
    return 0;
}

// ---- drawing ----

typedef struct { int x, y, w, h, act, arg; } hit_t;
enum { H_SIDE = 1, H_ROW, H_PLAY, H_PREV, H_NEXT, H_SEEK, H_VOL, H_LIKE, H_SHUF, H_REP, H_NOW, H_TAB, H_SEARCHBOX, H_PICK,
       H_ARTIST, H_SAVE, H_QROW };
#define NHIT 160
static hit_t hits[NHIT];
static int nhit;
static void hit(int x, int y, int w, int h, int act, int arg) {
    if (nhit < NHIT) hits[nhit++] = (hit_t){ x, y, w, h, act, arg };
}

static void fmt_time(int ms, char *out, int cap) {
    int s = ms / 1000;
    if (s >= 3600) snprintf(out, (size_t)cap, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else snprintf(out, (size_t)cap, "%d:%02d", s / 60, s % 60);
}

static void fmt_count(uint32_t n, char *out, int cap) {
    if (n >= 1000000) snprintf(out, (size_t)cap, "%u.%uM", n / 1000000, n / 100000 % 10);
    else if (n >= 1000) snprintf(out, (size_t)cap, "%u.%uK", n / 1000, n / 100 % 10);
    else snprintf(out, (size_t)cap, "%u", n);
}

static uint32_t tint(const char *s) {
    static const uint32_t c[] = { 0x4C8DF6, 0x26A69A, 0x4CAF6A, 0xE0A030, 0xE5534B, 0x8C7CF0, 0xFF5500, 0x5C6BC0 };
    return c[hash(s) % 8];
}

static void art(const char *url, const char *name, int x, int y, int s, int big, int r) {
    img_t *m = url[0] ? img_get(url, big) : 0;
    if (m && m->px) { gfx_image_rr(x, y, s, s, m->px, m->w, m->h, r, 255); return; }
    gfx_rrect(x, y, s, s, r, gfx_shade(tint(name), th.dark ? -45 : 30), 255);
    char ini[2] = { name[0] ? name[0] : '?', 0 };
    text_c(x + s / 2, y + s / 2, ini, FONT_SEMIBOLD, s / 2 > S(10) ? s / 2 : S(10), 0xFFFFFF);
}

static void tri(int x0, int y0, int h, int dir, uint32_t c) {
    for (int i = 0; i < h; i++) {
        int w = (h / 2 - (i < h / 2 ? h / 2 - i : i - h / 2)) * 1 + 1;
        if (dir > 0) gfx_fill(x0, y0 + i, w, 1, c);
        else gfx_fill(x0 + h / 2 - w, y0 + i, w, 1, c);
    }
}

static void icon_play(int cx, int cy, int s, int playing, uint32_t c) {
    if (playing) { gfx_fill(cx - s / 3, cy - s / 2, s / 4 + 1, s, c); gfx_fill(cx + s / 12, cy - s / 2, s / 4 + 1, s, c); }
    else tri(cx - s / 3, cy - s / 2, s, 1, c);
}
static void icon_skip(int cx, int cy, int s, int dir, uint32_t c) {
    if (dir > 0) { tri(cx - s / 2, cy - s / 2, s, 1, c); gfx_fill(cx + s / 6, cy - s / 2, S(2), s, c); }
    else { gfx_fill(cx - s / 6 - S(2), cy - s / 2, S(2), s, c); tri(cx - s / 6, cy - s / 2, s, -1, c); }
}
static void heart_fill(float cx, float cy, float s, uint32_t c) {
    float r = s * 0.27f;
    gfx_circle(cx - r * 0.95f, cy - r * 0.4f, r, c, 255);
    gfx_circle(cx + r * 0.95f, cy - r * 0.4f, r, c, 255);
    int top = (int)(cy - r * 0.2f), h = (int)(s * 0.5f) + 1;
    for (int i = 0; i < h; i++) {
        int w = (int)((float)(h - i) * 1.9f * r * 1.05f / (float)h);
        gfx_fill((int)cx - w, top + i, 2 * w + 1, 1, c);
    }
}

static void icon_heart(int cx, int cy, int s, int on, uint32_t c, uint32_t bg) {
    heart_fill((float)cx, (float)cy, (float)s, c);
    if (!on) heart_fill((float)cx, (float)cy - 0.4f, (float)s - 4.0f * (float)S(1) - 1.0f, bg);
}

static int is_now(const item_t *it) { return A.have_now && it->kind == K_TRACK && it->id == A.now.id; }

static void draw_row(const item_t *it, int x, int y, int w, int rh, int on, int idx, int act) {
    if (it->kind == K_HEAD) {
        text_l(x + S(4), y + rh - S(16), it->title, FONT_SEMIBOLD, S(15), th.text);
        if (it->artist[0]) text_r(x + w - S(8), y + rh - S(16), it->artist, FONT_REGULAR, S(12), th.faint);
        return;
    }
    if (on) { gfx_rrect(x, y, w, rh - S(2), S(4), th.sel, 255); if (A.focus == F_LIST) gfx_fill(x, y + S(8), S(2), rh - S(18), th.accent); }
    hit(x, y, w, rh, act, idx);
    if (it->kind == K_GENRE) {
        int bx = x + S(14), by = y + rh / 2 - S(8);
        gfx_rrect_stroke(bx, by, S(16), S(16), S(3), 1, it->on ? th.accent : th.faint, 255);
        if (it->on) gfx_rrect(bx + S(4), by + S(4), S(8), S(8), S(2), th.accent, 255);
        text_l(bx + S(26), y + rh / 2, it->title, FONT_MEDIUM, S(14), th.text);
        return;
    }
    int ts = rh - S(12), tx = x + S(10);
    art(it->art, it->kind == K_USER ? it->title : it->artist[0] ? it->artist : it->title, tx, y + S(5), ts, 0, it->kind == K_USER ? ts / 2 : S(3));
    int lx = tx + ts + S(12), right = x + w - S(12);
    char b[64];
    uint32_t tc = is_now(it) ? th.accent : th.text;
    if (it->kind == K_TRACK) {
        if (it->title[0]) {
            fmt_time(it->ms, b, sizeof b);
            right -= text_r(right, y + rh / 2, b, FONT_MONO, S(11), th.sub) + S(16);
            if (it->plays && w > S(520)) {
                char c[24]; fmt_count(it->plays, c, sizeof c);
                snprintf(b, sizeof b, "%s plays", c);
                right -= text_r(right, y + rh / 2, b, FONT_REGULAR, S(11), th.faint) + S(16);
            }
            if (liked(it->id)) { icon_heart(right - S(6), y + rh / 2, S(12), 1, ORANGE, 0); right -= S(22); }
            if (it->preview || it->blocked) right -= text_r(right, y + rh / 2, it->blocked ? "unavailable" : "preview", FONT_MONO, S(10), 0xE0A030) + S(12);
        }
        if (is_now(it)) { icon_play(lx + S(5), y + rh / 2 - S(7), S(10), music_state() == MU_PLAYING, th.accent); lx += S(16); }
        text_fit_l(lx, y + rh / 2 - S(8), it->title[0] ? it->title : "Loading\x85", right - lx, FONT_MEDIUM, S(14), tc);
        text_fit_l(lx, y + rh / 2 + S(10), it->artist, right - lx, FONT_REGULAR, S(12), th.sub);
    } else {
        if (it->kind == K_PLAYLIST) {
            snprintf(b, sizeof b, "%u tracks", it->count);
            right -= text_r(right, y + rh / 2, b, FONT_REGULAR, S(11), th.sub) + S(16);
        } else {
            char c[24]; fmt_count(it->count, c, sizeof c);
            snprintf(b, sizeof b, "%s followers", c);
            right -= text_r(right, y + rh / 2, b, FONT_REGULAR, S(11), th.sub) + S(16);
        }
        text_fit_l(lx, y + rh / 2 - S(8), it->title, right - lx, FONT_MEDIUM, S(14), th.text);
        text_fit_l(lx, y + rh / 2 + S(10), it->kind == K_PLAYLIST ? it->artist : it->artist[0] ? it->artist : "Artist",
                   right - lx, FONT_REGULAR, S(12), th.sub);
    }
}

static void draw_list(view_t *v, int x, int y, int w, int h) {
    int rh = S(52);
    int rows = h / rh;
    if (rows < 1) rows = 1;
    if (v->sel < v->top) v->top = v->sel;
    if (v->sel >= v->top + rows) v->top = v->sel - rows + 1;
    if (v->top > 0 && v->top < v->L.n && v->L.v[v->top - 1].kind == K_HEAD && v->sel - (v->top - 1) < rows) v->top--;
    if (v->top < 0) v->top = 0;
    gfx_clip_push(x, y, w, h);
    for (int i = v->top; i < v->L.n && (i - v->top) * rh < h; i++)
        draw_row(&v->L.v[i], x, y + (i - v->top) * rh, w, rh, i == v->sel, i, A.view == V_QUEUE ? H_QROW : H_ROW);
    gfx_clip_pop();
    if (v->L.n > rows) {
        int bh = h * rows / v->L.n, by = y + h * v->top / v->L.n;
        if (bh < S(20)) bh = S(20);
        gfx_fill(x + w - S(3), by, S(3), bh, th.line);
    }
}

static void draw_side(int x, int y, int w, int h) {
    gfx_fill(x, y, w, h, th.bar);
    gfx_fill(x + w - 1, y, 1, h, th.line);
    int cy = y + S(22);
    {
        int lx = x + S(18);
        gfx_circle((float)lx + S(5), (float)cy, (float)S(5), ORANGE, 255);
        text_l(lx + S(16), cy, "SoundCloud", FONT_BOLD, S(15), th.text);
    }
    cy += S(30);
    static const char *const names[5] = { "For you", "Search", "Likes", "Recently played", "Queue" };
    int cur = side_index(), rh = S(30);
    for (int i = 0; i < side_count(); i++) {
        if (i == 5) {
            cy += S(8);
            text_l(x + S(18), cy + S(8), "PLAYLISTS", FONT_MONO, S(10), th.faint);
            cy += S(22);
        }
        if (cy + rh > y + h) break;
        int on = i == cur;
        if (on) {
            gfx_fill(x, cy, w - 1, rh, th.sel);
            gfx_fill(x, cy + S(6), S(2), rh - S(12), A.focus == F_SIDE ? th.accent : th.faint);
        }
        char label[80];
        if (i < 5) {
            const char *c = "";
            char n[16] = "";
            if (i == 2 && A.likes.L.n) { snprintf(n, sizeof n, "%d", A.likes.L.n); c = n; }
            if (i == 4 && A.queue.L.n) { snprintf(n, sizeof n, "%d", A.queue.L.n); c = n; }
            text_l(x + S(18), cy + rh / 2, names[i], FONT_MEDIUM, S(13), on ? th.text : th.sub);
            if (c[0]) text_r(x + w - S(14), cy + rh / 2, c, FONT_MONO, S(10), th.faint);
        } else if (i < 5 + A.npl) {
            snprintf(label, sizeof label, "%s", A.pl[i - 5].name);
            text_fit_l(x + S(18), cy + rh / 2, label, w - S(50), FONT_MEDIUM, S(13), on ? th.text : th.sub);
            snprintf(label, sizeof label, "%d", A.pl[i - 5].v.L.n);
            text_r(x + w - S(14), cy + rh / 2, label, FONT_MONO, S(10), th.faint);
        } else text_l(x + S(18), cy + rh / 2, "+ New playlist", FONT_MEDIUM, S(13), th.accent);
        hit(x, cy, w, rh, H_SIDE, i);
        cy += rh;
    }
}

static void draw_bar(int x, int y, int w, int h) {
    gfx_fill(x, y, w, h, th.bar);
    gfx_fill(x, y, w, 1, th.line);
    int st = music_state();
    if (!A.have_now) {
        text_l(x + S(18), y + h / 2, "Nothing playing. Pick a track and press Return.", FONT_REGULAR, S(13), th.faint);
        return;
    }
    int as = h - S(16);
    int cx = x + w / 2, cy = y + S(20), ic = S(14);
    int pw = w / 3, px = cx - pw / 2, py = y + h - S(16);
    art(A.now.art, A.now.artist, x + S(12), y + S(8), as, 0, S(3));
    int lx = x + S(12) + as + S(12), lend = px - S(52), lw = lend - S(28) - lx;
    hit(x, y, lend - S(20) - x, h, H_NOW, 0);
    text_fit_l(lx, y + h / 2 - S(9), A.now.title, lw, FONT_MEDIUM, S(13), th.text);
    text_fit_l(lx, y + h / 2 + S(9), A.now.artist, lw, FONT_REGULAR, S(12), th.sub);
    int heart_x = lend - S(10);
    icon_heart(heart_x, y + h / 2, S(16), liked(A.now.id), liked(A.now.id) ? ORANGE : th.sub, th.bar);
    hit(heart_x - S(12), y, S(24), h, H_LIKE, 0);

    uint32_t c = th.text;
    icon_skip(cx - S(40), cy, ic, -1, c); hit(cx - S(54), y, S(28), S(36), H_PREV, 0);
    gfx_circle((float)cx, (float)cy, (float)S(14), th.text, 255);
    icon_play(cx + (st == MU_PLAYING ? 0 : S(2)), cy, S(12), st == MU_PLAYING || (st == MU_LOADING && !music_buffering()), th.bar);
    hit(cx - S(16), y, S(32), S(36), H_PLAY, 0);
    icon_skip(cx + S(40), cy, ic, 1, c); hit(cx + S(26), y, S(28), S(36), H_NEXT, 0);

    int pos = music_pos_ms(), len = music_len_ms() ? music_len_ms() : A.now.ms;
    char t0[16], t1[16];
    fmt_time(pos, t0, sizeof t0); fmt_time(len, t1, sizeof t1);
    text_r(px - S(10), py, t0, FONT_MONO, S(10), th.sub);
    text_l(px + pw + S(10), py, t1, FONT_MONO, S(10), th.sub);
    gfx_rrect(px, py - S(2), pw, S(4), S(2), th.line, 255);
    int ahead = len ? (int)((int64_t)pw * (pos + music_ahead_ms()) / len) : 0;
    if (ahead > pw) ahead = pw;
    gfx_rrect(px, py - S(2), ahead, S(4), S(2), gfx_shade(th.line, th.dark ? 30 : -15), 255);
    int fill = len ? (int)((int64_t)pw * pos / len) : 0;
    if (fill > pw) fill = pw;
    gfx_rrect(px, py - S(2), fill, S(4), S(2), ORANGE, 255);
    hit(px, py - S(8), pw, S(16), H_SEEK, pw);

    int rx = x + w - S(16);
    char b[48];
    snprintf(b, sizeof b, "%s %d%%", sound_muted() ? "muted" : "vol", sound_volume());
    int vw = S(70);
    gfx_rrect(rx - vw, y + h / 2 + S(10), vw, S(3), S(1), th.line, 255);
    gfx_rrect(rx - vw, y + h / 2 + S(10), vw * (sound_muted() ? 0 : sound_volume()) / 100, S(3), S(1), th.sub, 255);
    text_r(rx, y + h / 2 - S(4), b, FONT_MONO, S(10), sound_muted() ? 0xE0A030 : th.sub);
    hit(rx - vw, y + h / 2 + S(2), vw, S(18), H_VOL, vw);
    rx -= vw + S(16);
    const char *rp = A.repeat == REP_ONE ? "repeat 1" : "repeat";
    int room_left = px + pw + S(56);
    int tw = font_width(FONT_MONO, S(10), rp, -1);
    if (rx - tw > room_left) {
        text_r(rx, y + h / 2, rp, FONT_MONO, S(10), A.repeat ? th.accent : th.faint);
        hit(rx - tw, y, tw, h, H_REP, 0);
        rx -= tw + S(12);
        tw = font_width(FONT_MONO, S(10), "shuffle", -1);
        if (rx - tw > room_left) {
            text_r(rx, y + h / 2, "shuffle", FONT_MONO, S(10), A.shuffle ? th.accent : th.faint);
            hit(rx - tw, y, tw, h, H_SHUF, 0);
        }
    }
    const char *m = st == MU_ERROR ? music_msg() : music_buffering() ? (st == MU_LOADING ? "loading" : "buffering") : "";
    int mw = cx - S(70) - (heart_x + S(18));
    if (m[0] && mw > S(30)) {
        uint32_t mc = st == MU_ERROR ? 0xE5534B : th.faint;
        if (font_width(FONT_MONO, S(10), m, -1) > mw) text_fit_l(heart_x + S(18), cy, m, mw, FONT_MONO, S(10), mc);
        else text_r(cx - S(70), cy, m, FONT_MONO, S(10), mc);
    }
}

static void draw_now(int x, int y, int w, int h) {
    if (!A.have_now) { text_l(x + S(32), y + S(40), "Nothing playing yet.", FONT_REGULAR, S(14), th.sub); return; }
    wave_fetch();
    int pad = S(32), as = h - S(150);
    if (as > S(300)) as = S(300);
    if (as > w / 3) as = w / 3;
    art(A.now.art, A.now.artist, x + pad, y + pad, as, 1, S(6));
    int tx = x + pad + as + S(28), tw = x + w - pad - tx;
    text_fit_l(tx, y + pad + S(18), A.now.title, tw, FONT_SEMIBOLD, S(24), th.text);
    text_fit_l(tx, y + pad + S(48), A.now.artist, tw, FONT_MEDIUM, S(15), th.sub);
    hit(tx, y + pad + S(36), font_width(FONT_MEDIUM, S(15), A.now.artist, -1), S(24), H_ARTIST, 0);
    char b[160], c1[24], c2[24];
    fmt_count(A.now.plays, c1, sizeof c1); fmt_count(A.now.likes, c2, sizeof c2);
    snprintf(b, sizeof b, "%s plays  \xB7  %s likes%s", c1, c2, A.now.preview ? "  \xB7  30-second preview (Go+)" : "");
    text_l(tx, y + pad + S(76), b, FONT_REGULAR, S(12), th.faint);
    snprintf(b, sizeof b, "%sshuffle %s  \xB7  repeat %s  \xB7  autoplay %s", liked(A.now.id) ? "liked  \xB7  " : "",
             A.shuffle ? "on" : "off", A.repeat == REP_ALL ? "all" : A.repeat == REP_ONE ? "one" : "off",
             A.autoplay ? "on" : "off");
    text_l(tx, y + pad + S(98), b, FONT_MONO, S(11), th.sub);

    int qy = y + pad + S(130);
    text_l(tx, qy, "Up next", FONT_SEMIBOLD, S(13), th.text);
    qy += S(14);
    int shown = 0;
    for (int k = 1; k <= 6 && qy + S(40) < y + pad + as; k++) {
        int i;
        if (A.shuffle && A.order && A.norder == A.queue.L.n) { int p = order_pos() + k; if (p >= A.norder) break; i = A.order[p]; }
        else { i = A.qi + k; if (i >= A.queue.L.n) break; }
        const item_t *it = &A.queue.L.v[i];
        art(it->art, it->artist, tx, qy, S(32), 0, S(2));
        text_fit_l(tx + S(42), qy + S(9), it->title, tw - S(42), FONT_MEDIUM, S(12), th.text);
        text_fit_l(tx + S(42), qy + S(24), it->artist, tw - S(42), FONT_REGULAR, S(11), th.sub);
        hit(tx, qy, tw, S(36), H_QROW, i);
        qy += S(40);
        shown++;
    }
    if (!shown) text_l(tx, qy + S(10), A.autoplay ? "Autoplay picks something similar next." : "That's the end of the queue.",
                       FONT_REGULAR, S(12), th.faint);

    int wy = y + pad + as + S(24), wh = h - (wy - y) - S(40), wx = x + pad, ww = w - 2 * pad;
    if (wh > S(90)) wh = S(90);
    if (wh < S(24)) return;
    int pos = music_pos_ms(), len = music_len_ms() ? music_len_ms() : A.now.ms;
    int at = len ? (int)((int64_t)ww * pos / len) : 0;
    int nb = A.nwave ? A.nwave : 120, bw = ww / nb;
    if (bw < 2) bw = 2;
    for (int i = 0; i < nb; i++) {
        int bx = wx + i * ww / nb;
        int v = A.nwave ? A.wave[i] : 20;
        int bh = v * wh / 255;
        if (bh < S(2)) bh = S(2);
        gfx_fill(bx, wy + wh - bh, bw - 1, bh, bx < wx + at ? ORANGE : gfx_shade(th.line, th.dark ? 25 : -10));
    }
    hit(wx, wy, ww, wh, H_SEEK, -ww);
    char t0[16], t1[16];
    fmt_time(pos, t0, sizeof t0); fmt_time(len, t1, sizeof t1);
    text_l(wx, wy + wh + S(14), t0, FONT_MONO, S(11), th.sub);
    text_r(wx + ww, wy + wh + S(14), t1, FONT_MONO, S(11), th.sub);
    text_c(wx + ww / 2, wy + wh + S(14), "Space  play/pause    " TXT_LARROW " " TXT_RARROW "  seek    Up/Down  volume    n p  next/previous    l  like    v  back",
           FONT_REGULAR, S(11), th.faint);
}

static void draw_overlay(int x, int y, int w, int h) {
    if (!A.picker && !A.naming && !A.renaming) return;
    int bw = S(380), bh = A.picker ? S(80) + (A.npl + 1) * S(32) : S(130);
    if (bh > h - S(40)) bh = h - S(40);
    int bx = x + (w - bw) / 2, by = y + (h - bh) / 2;
    gfx_rrect(bx - 1, by - 1, bw + 2, bh + 2, S(6), th.line, 255);
    gfx_rrect(bx, by, bw, bh, S(6), th.surface, 255);
    if (A.picker) {
        text_l(bx + S(18), by + S(24), "Add to playlist", FONT_SEMIBOLD, S(15), th.text);
        text_fit_l(bx + S(18), by + S(46), A.pick.title, bw - S(36), FONT_REGULAR, S(12), th.sub);
        int ry = by + S(62);
        for (int i = 0; i <= A.npl && ry + S(32) <= by + bh; i++) {
            int on = i == A.psel;
            if (on) gfx_rrect(bx + S(8), ry, bw - S(16), S(30), S(4), th.sel, 255);
            text_l(bx + S(20), ry + S(15), i < A.npl ? A.pl[i].name : "+ New playlist", FONT_MEDIUM, S(13), i < A.npl ? th.text : th.accent);
            hit(bx + S(8), ry, bw - S(16), S(30), H_PICK, i);
            ry += S(32);
        }
    } else {
        text_l(bx + S(18), by + S(26), A.renaming ? "Rename playlist" : "New playlist", FONT_SEMIBOLD, S(15), th.text);
        gfx_rrect(bx + S(18), by + S(50), bw - S(36), S(34), S(4), th.accent, 255);
        gfx_rrect(bx + S(19), by + S(51), bw - S(38), S(32), S(3), th.bg, 255);
        char b[110]; snprintf(b, sizeof b, "%s_", A.input);
        text_fit_l(bx + S(28), by + S(67), b, bw - S(56), FONT_MEDIUM, S(14), th.text);
        text_l(bx + S(18), by + S(108), "Return  save     Esc  cancel", FONT_REGULAR, S(11), th.faint);
    }
}

static void sc_draw(int x, int y, int w, int h) {
    init_once();
    nhit = 0;
    gfx_fill(x, y, w, h, th.bg);
    int sw = S(196), bh = S(64);
    if (sw > w / 3) sw = w / 3;
    draw_side(x, y, sw, h - bh);
    draw_bar(x, y + h - bh, w, bh);
    int cx = x + sw + S(24), cw = w - sw - S(40), cy = y + S(16), ch = h - bh - S(16);
    if (A.view == V_NOW) { draw_now(x + sw, y, w - sw, h - bh); draw_overlay(x, y, w, h); return; }
    view_t *v = cur_view();
    if (A.view == V_SEARCH) {
        int on = A.focus == F_INPUT;
        gfx_rrect(cx, cy, cw, S(38), S(5), on ? th.accent : th.line, 255);
        gfx_rrect(cx + 1, cy + 1, cw - 2, S(36), S(4), th.surface, 255);
        hit(cx, cy, cw, S(38), H_SEARCHBOX, 0);
        char b[120];
        snprintf(b, sizeof b, "%s%s", A.query, on && (now_ms() / 500) % 2 ? "_" : "");
        text_fit_l(cx + S(14), cy + S(19), A.query[0] || on ? b : "Search for tracks, playlists or artists", cw - S(28),
                   FONT_MEDIUM, S(14), A.query[0] ? th.text : th.faint);
        cy += S(50);
        static const char *const tabs[3] = { "Tracks", "Playlists", "Artists" };
        int tx = cx;
        for (int t = 0; t < 3; t++) {
            int tw2 = font_width(FONT_SEMIBOLD, S(13), tabs[t], -1) + S(20);
            if (t == A.stab) { gfx_rrect(tx, cy, tw2, S(26), S(4), th.sel, 255); gfx_fill(tx + S(6), cy + S(24), tw2 - S(12), S(2), th.accent); }
            text_c(tx + tw2 / 2, cy + S(13), tabs[t], FONT_SEMIBOLD, S(13), t == A.stab ? th.text : th.sub);
            hit(tx, cy, tw2, S(26), H_TAB, t);
            tx += tw2 + S(6);
        }
        text_r(cx + cw, cy + S(13), "Tab  switch", FONT_REGULAR, S(11), th.faint);
        cy += S(36);
    } else {
        const char *title = v->title, *sub = v->sub;
        char sb[160];
        if (A.view == V_PL) { title = A.pl[A.plv].name; snprintf(sb, sizeof sb, "Your playlist  \xB7  %d tracks", v->L.n); sub = sb; }
        else if (A.view == V_LIKES) { snprintf(sb, sizeof sb, "%d tracks you liked", v->L.n); sub = sb; }
        else if (A.view == V_HISTORY) { sub = "The last 200 tracks you played"; }
        else if (A.view == V_QUEUE) { snprintf(sb, sizeof sb, "%d tracks%s", v->L.n, A.autoplay ? "  \xB7  autoplay on" : ""); sub = sb; }
        else if (A.view == V_FORYOU) sub = A.fy_pending ? "Mixing\x85" : "Fresh picks every time you press F";
        text_fit_l(cx, cy + S(16), title, cw - S(160), FONT_SEMIBOLD, S(22), th.text);
        text_fit_l(cx, cy + S(42), sub, cw, FONT_REGULAR, S(12), th.sub);
        if (A.view == V_REMOTE && v->L.n) {
            int tw2 = text_r(cx + cw, cy + S(16), "S  save as playlist", FONT_MEDIUM, S(12), th.accent);
            hit(cx + cw - tw2, cy, tw2, S(30), H_SAVE, 0);
        }
        cy += S(62);
    }
    int lh = y + h - bh - cy - S(28);
    if (v->busy && !v->L.n) text_l(cx, cy + S(20), "Loading\x85", FONT_REGULAR, S(14), th.sub);
    else if (v->err[0] && !v->L.n) text_l(cx, cy + S(20), v->err, FONT_REGULAR, S(14), th.sub);
    else if (!v->L.n) {
        const char *e = A.view == V_LIKES ? "Nothing liked yet. Press L on a track you like." :
                        A.view == V_HISTORY ? "Nothing played yet." :
                        A.view == V_QUEUE ? "The queue is empty. Play something." :
                        A.view == V_PL ? "Empty. Press A on any track to add it here." :
                        A.view == V_SEARCH ? "Type what you're looking for and press Return." : "";
        text_l(cx, cy + S(20), e, FONT_REGULAR, S(14), th.sub);
    } else draw_list(v, cx - S(8), cy, cw + S(8), lh);
    if (A.confirm_del) text_l(cx, y + h - bh - S(16), "Press Ctrl+Delete again to delete this playlist.", FONT_MEDIUM, S(12), 0xE0A030);
    else {
        const char *hint = A.view == V_PL ? "Return play   Del remove   Alt+Up/Down move   F2 rename   Ctrl+Del delete   L like   Q play next" :
                           A.view == V_QUEUE ? "Return play   Del remove   Alt+Up/Down move   V now playing" :
                           "Return play   Space pause   N/P next/prev   L like   A add to playlist   Q play next   G artist   V now playing";
        text_fit_l(cx, y + h - bh - S(14), hint, cw, FONT_REGULAR, S(11), th.faint);
    }
    draw_overlay(x, y, w, h);
    (void)ch;
}

// ---- pointer ----

static void sc_pointer(const input_ev_t *e, int x, int y, int w, int h) {
    (void)x; (void)y; (void)w; (void)h;
    static int was;
    int click = (e->buttons & 1) && !(was & 1);
    was = e->buttons;
    view_t *v = cur_view();
    if (e->wheel && v && A.view != V_NOW) {
        v->top -= e->wheel * 3;
        if (v->top < 0) v->top = 0;
        if (v->top > v->L.n - 1) v->top = v->L.n > 0 ? v->L.n - 1 : 0;
        if (v->sel < v->top) v->sel = v->top;
        return;
    }
    if (!click) return;
    for (int i = nhit - 1; i >= 0; i--) {
        hit_t *k = &hits[i];
        if (!ui_hit(e->x, e->y, k->x, k->y, k->w, k->h)) continue;
        if ((A.picker || A.naming || A.renaming) && k->act != H_PICK) { A.picker = A.naming = A.renaming = 0; return; }
        switch (k->act) {
        case H_SIDE:
            A.focus = F_SIDE;
            if (k->arg == side_count() - 1) { A.naming = 1; A.input[0] = 0; memset(&A.pick, 0, sizeof A.pick); }
            else side_go(k->arg);
            break;
        case H_ROW:
            A.focus = F_LIST;
            if (v->sel == k->arg) activate(); else v->sel = k->arg;
            break;
        case H_QROW: if (A.view == V_QUEUE && v->sel != k->arg) v->sel = k->arg; else play_index(k->arg); break;
        case H_PLAY: music_toggle(); break;
        case H_PREV: prev_track(); break;
        case H_NEXT: next_track(1); break;
        case H_LIKE: toggle_like(&A.now); break;
        case H_SHUF: A.shuffle = !A.shuffle; make_order(); save_prefs(); break;
        case H_REP: A.repeat = (A.repeat + 1) % 3; save_prefs(); break;
        case H_NOW: if (A.view != V_NOW) go(V_NOW); else go_back(); break;
        case H_ARTIST: if (A.now.uid) open_artist(A.now.uid, A.now.artist, ""); break;
        case H_SAVE: save_remote_as_pl(); break;
        case H_TAB: A.stab = k->arg; break;
        case H_SEARCHBOX: A.focus = F_INPUT; break;
        case H_PICK:
            if (k->arg == A.npl) { A.picker = 0; A.naming = 1; A.input[0] = 0; }
            else { add_to_pl(k->arg, &A.pick); A.picker = 0; }
            break;
        case H_SEEK: {
            int ww = k->arg < 0 ? -k->arg : k->arg;
            int len = music_len_ms() ? music_len_ms() : A.now.ms;
            music_seek_ms((int)((int64_t)(e->x - k->x) * len / (ww ? ww : 1)));
            break;
        }
        case H_VOL: sound_set_volume((e->x - k->x) * 100 / (k->arg ? k->arg : 1)); break;
        }
        return;
    }
}

// ---- ticking ----

static uint64_t last_draw_tick;

int soundcloud_now(char *out, int cap) {
    if (!A.inited || !A.have_now) return 0;
    int st = music_state();
    if (st == MU_IDLE || st == MU_ERROR) return 0;
    snprintf(out, (size_t)cap, "%s \xB7 %s", A.now.title, A.now.artist);
    return st == MU_PLAYING || st == MU_LOADING ? 1 : 2;
}

void soundcloud_background(void) {
    if (!A.inited) return;
    static uint64_t sig;
    uint64_t s2 = A.now.id * 8 + (uint64_t)music_state();
    if (s2 != sig) { sig = s2; shell_request_frame(); }
    jobs_poll(shell_current() == &app_soundcloud ? 6 : 3);
    if (shell_current() == &app_soundcloud) imgs_poll(6);
    if (music_take_ended()) next_track(0);
    int st = music_state();
    if (st == MU_PLAYING) A.cid_retry = 0;
    if (st == MU_ERROR && A.have_now) {
        int he = music_http_error();
        if (!A.err_at) {
            A.err_at = now_ms();
            if ((he == 401 || he == 403) && A.cid_retry < 1) { A.cid_retry++; A.refetch = 1; cid_refresh(); }
            else shell_toast("Can't play this one", music_msg());
        }
        if (A.refetch) {
            if (!job_on && !jn) { A.refetch = 0; A.err_at = 0; start_track(&A.now, music_pos_ms()); }
        } else if (now_ms() - A.err_at > 2500 && A.qi + 1 < A.queue.L.n) { A.err_at = 0; next_track(1); }
    }
}

static int sc_tick(void) {
    init_once();
    int changed = 0;
    int st = music_state();
    if (st != A.last_state) { A.last_state = st; changed = 1; }
    uint64_t now = now_ms();
    if (now - last_draw_tick >= (st == MU_PLAYING ? 250u : 1000u)) { last_draw_tick = now; changed = 1; }
    if (A.view == V_FORYOU && !A.foryou.L.n && !A.fy_pending) fy_build();
    return changed;
}

static void sc_open(void) {
    init_once();
    if (A.view == V_FORYOU && A.fy_at && now_ms() - A.fy_at > 30 * 60 * 1000 && !A.fy_pending) fy_build();
}

int soundcloud_dev(const char *q, char *out, int cap) {
    init_once();
    int n = 0;
    char a[200];
    if (url_param(q, "search", a, sizeof a)) { snprintf(A.query, sizeof A.query, "%s", a); go(V_SEARCH); run_search(); }
    if (url_param(q, "play", a, sizeof a)) {
        item_t t; memset(&t, 0, sizeof t);
        t.kind = K_TRACK; t.id = strtoull(a, 0, 10); snprintf(t.title, sizeof t.title, "Track %s", a);
        list_t one = { &t, 1, 1 };
        play_list(&one, 0);
    }
    if (url_param(q, "row", a, sizeof a)) { view_t *v = cur_view(); if (v) { v->sel = atoi(a); activate(); } }
    if (url_param(q, "view", a, sizeof a)) go(atoi(a));
    if (url_param(q, "seek", a, sizeof a)) music_seek_ms(atoi(a) * 1000);
    if (strstr(q, "toggle")) music_toggle();
    if (strstr(q, "next")) next_track(1);
    if (strstr(q, "foryou")) fy_build();
    if (strstr(q, "cid")) cid_refresh();
    n += snprintf(out + n, (size_t)(cap - n), "client id %.8s..., jobs %d%s, view %d, queue %d at %d, likes %d, history %d, playlists %d\n",
                  A.cid, jn, job_on ? " (one running)" : "", A.view, A.queue.L.n, A.qi, A.likes.L.n, A.hist.L.n, A.npl);
    if (A.have_now) n += snprintf(out + n, (size_t)(cap - n), "now: %llu %s - %s\n", (unsigned long long)A.now.id, A.now.artist, A.now.title);
    n += music_debug(out + n, cap - n);
    view_t *v = cur_view();
    for (int i = 0; v && i < v->L.n && i < 30 && n < cap - 200; i++)
        n += snprintf(out + n, (size_t)(cap - n), "%c %2d %d %llu %s - %s\n", i == v->sel ? '>' : ' ', i, v->L.v[i].kind,
                      (unsigned long long)v->L.v[i].id, v->L.v[i].artist, v->L.v[i].title);
    return n;
}

const app_t app_soundcloud = { "SoundCloud", ORANGE, G_MUSIC, sc_open, sc_key, sc_pointer, sc_draw, sc_tick, sc_esc };

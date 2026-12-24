// Where programs keep their sign-ins. Speaks org.freedesktop.secrets, starts when the first one asks and leaves when it gets quiet.
// They live in ~/.local/share/thunder/secrets, locked with a key that only your password opens. "key" next to it is that key, wrapped up in the password.
// If the PC signs you in by itself nobody types one, so then the key lies there bare.
#include <crypt.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <pwd.h>
#include <string.h>
#include <unistd.h>

#define ROOT "/org/freedesktop/secrets"
#define COL  ROOT "/collection/login"
#define DEF  ROOT "/aliases/default"
#define I    "org.freedesktop.Secret."
static const char xml[] = "<node>"
"<interface name='" I "Service'><method name='OpenSession'><arg type='s' direction='in'/><arg type='v' direction='in'/><arg type='v' direction='out'/><arg type='o' direction='out'/></method>"
"<method name='CreateCollection'><arg type='a{sv}' direction='in'/><arg type='s' direction='in'/><arg type='o' direction='out'/><arg type='o' direction='out'/></method>"
"<method name='SearchItems'><arg type='a{ss}' direction='in'/><arg type='ao' direction='out'/><arg type='ao' direction='out'/></method>"
"<method name='Unlock'><arg type='ao' direction='in'/><arg type='ao' direction='out'/><arg type='o' direction='out'/></method>"
"<method name='Lock'><arg type='ao' direction='in'/><arg type='ao' direction='out'/><arg type='o' direction='out'/></method>"
"<method name='GetSecrets'><arg type='ao' direction='in'/><arg type='o' direction='in'/><arg type='a{o(oayays)}' direction='out'/></method>"
"<method name='ReadAlias'><arg type='s' direction='in'/><arg type='o' direction='out'/></method><method name='SetAlias'><arg type='s' direction='in'/><arg type='o' direction='in'/></method>"
"<property name='Collections' type='ao' access='read'/></interface>"
"<interface name='" I "Collection'><method name='Delete'><arg type='o' direction='out'/></method><method name='SearchItems'><arg type='a{ss}' direction='in'/><arg type='ao' direction='out'/></method>"
"<method name='CreateItem'><arg type='a{sv}' direction='in'/><arg type='(oayays)' direction='in'/><arg type='b' direction='in'/><arg type='o' direction='out'/><arg type='o' direction='out'/></method>"
"<property name='Items' type='ao' access='read'/><property name='Label' type='s' access='readwrite'/><property name='Locked' type='b' access='read'/><property name='Created' type='t' access='read'/><property name='Modified' type='t' access='read'/></interface>"
"<interface name='" I "Item'><method name='Delete'><arg type='o' direction='out'/></method><method name='GetSecret'><arg type='o' direction='in'/><arg type='(oayays)' direction='out'/></method><method name='SetSecret'><arg type='(oayays)' direction='in'/></method>"
"<property name='Locked' type='b' access='read'/><property name='Attributes' type='a{ss}' access='readwrite'/><property name='Label' type='s' access='readwrite'/><property name='Created' type='t' access='read'/><property name='Modified' type='t' access='read'/></interface>"
"<interface name='" I "Session'><method name='Close'/></interface></node>";

struct item { char *path, *label, *type; GVariant *at; GBytes *s; guint64 made, mod; guint reg; };
static GList *all; static GDBusConnection *bus; static GDBusNodeInfo *node; static GMainLoop *loop; static char *file; static guint next = 1, nap;

static GSubprocess *door;
static gboolean leave(gpointer d) { (void)d; if (door) return TRUE; nap = 0; g_main_loop_quit(loop); return FALSE; }
static void awake(void) { if (nap) g_source_remove(nap); nap = g_timeout_add_seconds(120, leave, NULL); }
static guint64 now(void) { return (guint64)g_get_real_time() / 1000000; }

// ---- the lock: ChaCha20, then HMAC-SHA256 over it. Every file gets keys of its own, made from the real one and 32 random bytes
static guint8 mk[32]; static int have; static char *kf, *rf, *nf; static GKeyFile *kx;
#define ROL(v, n) (v << n | v >> (32 - n))
#define Q(a, b, c, d) x[a] += x[b]; x[d] ^= x[a]; x[d] = ROL(x[d], 16); x[c] += x[d]; x[b] ^= x[c]; x[b] = ROL(x[b], 12); x[a] += x[b]; x[d] ^= x[a]; x[d] = ROL(x[d], 8); x[c] += x[d]; x[b] ^= x[c]; x[b] = ROL(x[b], 7);
static void chacha(const guint8 *key, guint8 *p, gsize n) {
    for (guint32 ct = 0; n; ct++) {
        guint32 s[16] = { 0x61707865, 0x3320646e, 0x79622d32, 0x6b206574 }, x[16]; memcpy(s + 4, key, 32); s[12] = ct; memcpy(x, s, 64);
        for (int i = 0; i < 10; i++) { Q(0, 4, 8, 12) Q(1, 5, 9, 13) Q(2, 6, 10, 14) Q(3, 7, 11, 15) Q(0, 5, 10, 15) Q(1, 6, 11, 12) Q(2, 7, 8, 13) Q(3, 4, 9, 14) }
        for (int i = 0; i < 16; i++) x[i] += s[i];
        gsize m = MIN(n, 64); for (gsize i = 0; i < m; i++) p[i] ^= ((guint8 *)x)[i]; p += m; n -= m;
    }
}
static void hmac(GChecksumType t, const guint8 *key, const guint8 *p, gsize n, guint8 *out, gsize m) { GHmac *h = g_hmac_new(t, key, 32); g_hmac_update(h, p, (gssize)n); g_hmac_get_digest(h, out, &m); g_hmac_unref(h); }
static void dice(guint8 *p, gsize n) { if (getentropy(p, n)) g_error("no random numbers"); }
static GBytes *seal(const guint8 *key, const void *p, gsize n) { guint8 *o = g_malloc(n + 64), k[64]; dice(o, 32); hmac(G_CHECKSUM_SHA512, key, o, 32, k, 64); memcpy(o + 32, p, n); chacha(k, o + 32, n); hmac(G_CHECKSUM_SHA256, k + 32, o, n + 32, o + 32 + n, 32); explicit_bzero(k, 64); return g_bytes_new_take(o, n + 64); }
static guint8 *unseal(const guint8 *key, const guint8 *p, gsize n, gsize *len) {
    if (n < 64) return NULL;
    guint8 k[64], m[32], bad = 0, *o = NULL; hmac(G_CHECKSUM_SHA512, key, p, 32, k, 64); hmac(G_CHECKSUM_SHA256, k + 32, p, n - 32, m, 32); for (int i = 0; i < 32; i++) bad |= m[i] ^ p[n - 32 + (gsize)i];
    if (!bad) { *len = n - 64; o = g_malloc(*len + 1); memcpy(o, p + 32, *len); chacha(k, o, *len); } explicit_bzero(k, 64); return o;
}

// ---- the key. crypt() makes guessing passwords slow, a hash of what it says is what the key gets wrapped in
static char *hex(const guint8 *p, gsize n) { GString *s = g_string_new(NULL); for (gsize i = 0; i < n; i++) g_string_append_printf(s, "%02x", p[i]); return g_string_free(s, FALSE); }
static gsize unhex(const char *s, guint8 *p, gsize max) { gsize n = 0; for (; s && g_ascii_isxdigit(s[0]) && g_ascii_isxdigit(s[1]) && n < max; s += 2) p[n++] = (guint8)(g_ascii_xdigit_value(s[0]) * 16 + g_ascii_xdigit_value(s[1])); return n; }
static char *say(const char *k) { return g_key_file_get_string(kx, "key", k, NULL); }
static int stretch(const char *pw, const char *salt, guint8 *k) { struct crypt_data *c = g_new0(struct crypt_data, 1); const char *h = crypt_r(pw, salt, c); int ok = h && *h == '$'; if (ok) { GChecksum *s = g_checksum_new(G_CHECKSUM_SHA256); gsize n = 32; g_checksum_update(s, (const guchar *)h, -1); g_checksum_get_digest(s, k, &n); g_checksum_free(s); } explicit_bzero(c, sizeof *c); g_free(c); return ok; }
static void wrap(const guint8 *k, const char *salt) { GBytes *b = seal(k, mk, 32); char *h = hex(g_bytes_get_data(b, NULL), g_bytes_get_size(b)); g_key_file_set_string(kx, "key", "salt", salt); g_key_file_set_string(kx, "key", "wrap", h); g_free(h); g_bytes_unref(b); }
static int opens(const char *pw) { char *s = say("salt"), *w = say("wrap"); guint8 k[32], b[96], *m; gsize n = 0; int ok = 0; if (s && w && unhex(w, b, 96) == 96 && stretch(pw, s, k) && (m = unseal(k, b, 96, &n))) { if (n == 32) { memcpy(mk, m, 32); have = ok = 1; } g_free(m); } g_free(s); g_free(w); return ok; }
static int put_(const char *f, const void *p, gsize n) { return g_file_set_contents_full(f, p, (gssize)n, G_FILE_SET_CONTENTS_CONSISTENT | G_FILE_SET_CONTENTS_DURABLE, 0600, NULL); }
static int alone(void) { char *t = NULL; struct passwd *p = getpwuid(getuid()); if (!g_file_get_contents("/etc/thunder/autologin", &t, NULL, NULL)) return 0; int r = p && !strcmp(g_strstrip(t), p->pw_name); g_free(t); return r; }
static int inhand(void) { char *t; gsize n; if (have || !g_file_get_contents(rf, &t, &n, NULL)) return have; if (n == 32) { memcpy(mk, t, 32); have = 1; } g_free(t); return have; }
static int bare(void) { char *b = say("bare"); if (!have && b && unhex(b, mk, 32) == 32) have = 1; g_free(b); return have; }
// Bare only where nobody types a password anyway
static int settle(void) { char *w = say("wrap"), *b; if (alone() || !w) { b = hex(mk, 32); g_key_file_set_string(kx, "key", "bare", b); g_free(b); } else g_key_file_remove_key(kx, "key", "bare", NULL); g_free(w); gsize n; char *t = g_key_file_to_data(kx, &n, NULL); int ok = put_(kf, t, n) && put_(rf, mk, 32); g_free(t); return ok; }
static void newlock(const char *pw) { guint8 k[32]; char *s = crypt_gensalt_ra("$y$", 0, NULL, 0); if (s && stretch(pw, s, k)) wrap(k, s); free(s); explicit_bzero(k, 32); }
// Somebody changed the password behind our back. What the new one makes is kept until we know what to do with the old things
static void later(const char *pw) { guint8 k[32]; char *s = crypt_gensalt_ra("$y$", 0, NULL, 0); if (s && stretch(pw, s, k)) { char *h = hex(k, 32), *t = g_strdup_printf("%s\n%s\n", s, h); put_(nf, t, strlen(t)); g_free(h); g_free(t); } free(s); explicit_bzero(k, 32); }
static void fromnext(void) { char *t = NULL; guint8 k[32]; if (g_file_get_contents(nf, &t, NULL, NULL)) { char **l = g_strsplit(t, "\n", 3); if (l[0] && l[1] && unhex(l[1], k, 32) == 32) wrap(k, l[0]); g_strfreev(l); g_unlink(nf); g_free(t); } }
static int lockwork(const char *how) {
    static char in[1024]; gsize n = 0; gssize r; if (!isatty(0)) while (n < sizeof in - 1 && (r = read(0, in + n, sizeof in - 1 - n)) > 0) { n += (gsize)r; if (memchr(in, 0, n)) break; }
    in[n] = 0; char *a = in, *b = strchr(in, '\n'); if (b) { *b++ = 0; b[strcspn(b, "\n")] = 0; } int ok = 0;
    if (!strcmp(how, "locked")) return inhand() || bare() || !g_file_test(kf, G_FILE_TEST_EXISTS);
    if (!strcmp(how, "open")) {
        int old = g_file_test(kf, G_FILE_TEST_EXISTS); if (*a ? opens(a) || bare() : inhand() || bare()) ok = 1; else if (!old) { dice(mk, 32); have = ok = 1; } else if (*a) later(a);
        if (ok) { char *w = say("wrap"); if (*a && !w) newlock(a); g_free(w); ok = settle(); }
    } else if (!strcmp(how, "change") && b) { if ((ok = opens(a) || inhand() || bare())) { newlock(b); ok = settle(); } }
    else if (!strcmp(how, "unlock")) { if ((ok = opens(a))) { fromnext(); ok = settle(); } }
    else if (!strcmp(how, "fresh")) { char *t = g_strdup_printf("%s.%lu", file, (unsigned long)now()), *u = g_strdup_printf("%s.%lu", kf, (unsigned long)now()); g_rename(file, t); g_rename(kf, u); g_key_file_unref(kx); kx = g_key_file_new(); dice(mk, 32); have = 1; fromnext(); ok = settle(); }
    explicit_bzero(in, sizeof in); explicit_bzero(mk, 32); return !ok;
}

static void save(void) {
    if (!have) return;
    GVariantBuilder b; g_variant_builder_init(&b, G_VARIANT_TYPE("a(sa{ss}aystt)"));
    for (GList *l = all; l; l = l->next) { struct item *i = l->data; g_variant_builder_add(&b, "(s@a{ss}@aystt)", i->label, i->at, g_variant_new_from_bytes(G_VARIANT_TYPE_BYTESTRING, i->s, TRUE), i->type, i->made, i->mod); }
    GVariant *v = g_variant_ref_sink(g_variant_builder_end(&b)); GBytes *s = seal(mk, g_variant_get_data(v), g_variant_get_size(v)); GByteArray *o = g_byte_array_new(); g_byte_array_append(o, (const guint8 *)"THS1", 4); g_byte_array_append(o, g_bytes_get_data(s, NULL), (guint)g_bytes_get_size(s)); put_(file, o->data, o->len); g_byte_array_unref(o); g_bytes_unref(s); g_variant_unref(v);
}
static gboolean fits(struct item *i, GVariant *want) {
    GVariantIter it; const char *k, *v, *h; g_variant_iter_init(&it, want);
    while (g_variant_iter_next(&it, "{&s&s}", &k, &v)) if (!g_variant_lookup(i->at, k, "&s", &h) || strcmp(h, v)) return FALSE;
    return TRUE;
}
static GVariant *paths(GVariant *want) { GVariantBuilder b; g_variant_builder_init(&b, G_VARIANT_TYPE("ao")); for (GList *l = all; l; l = l->next) { struct item *i = l->data; if (!want || fits(i, want)) g_variant_builder_add(&b, "o", i->path); } return g_variant_builder_end(&b); }
static struct item *at(const char *p) { for (GList *l = all; l; l = l->next) if (!strcmp(((struct item *)l->data)->path, p)) return l->data; return NULL; }
static GVariant *secret(struct item *i, const char *session) { return g_variant_new("(o@ay@ays)", session, g_variant_new_from_data(G_VARIANT_TYPE_BYTESTRING, "", 0, TRUE, NULL, NULL), g_variant_new_from_bytes(G_VARIANT_TYPE_BYTESTRING, i->s, TRUE), i->type); }
static void take(struct item *i, GVariant *s) { GVariant *v = g_variant_get_child_value(s, 2), *t = g_variant_get_child_value(s, 3); if (i->s) g_bytes_unref(i->s); i->s = g_variant_get_data_as_bytes(v); g_free(i->type); i->type = g_variant_dup_string(t, NULL); g_variant_unref(v); g_variant_unref(t); i->mod = now(); }
static void tell(const char *sig, const char *path) { g_dbus_connection_emit_signal(bus, NULL, COL, I "Collection", sig, g_variant_new("(o)", path), NULL); }

static void call(GDBusConnection *c, const char *who, const char *path, const char *in, const char *m, GVariant *a, GDBusMethodInvocation *r, gpointer d);
static GVariant *get(GDBusConnection *c, const char *who, const char *path, const char *in, const char *p, GError **e, gpointer d) {
    (void)c; (void)who; (void)e; (void)d; awake(); struct item *i = at(path);
    if (g_str_has_suffix(in, "Service")) { const char *o[] = { COL }; return g_variant_new_objv(o, 1); }
    if (!strcmp(p, "Items")) return paths(NULL);
    if (!strcmp(p, "Locked")) return g_variant_new_boolean(!have);
    if (!strcmp(p, "Attributes") && i) return g_variant_ref(i->at);
    if (!strcmp(p, "Label")) return g_variant_new_string(i ? i->label : "Login");
    return g_variant_new_uint64(!i ? 0 : *p == 'C' ? i->made : i->mod);
}
static gboolean set(GDBusConnection *c, const char *who, const char *path, const char *in, const char *p, GVariant *v, GError **e, gpointer d) {
    (void)c; (void)who; (void)in; (void)e; (void)d; awake(); struct item *i = at(path); if (!i) return TRUE;
    if (*p == 'L') { g_free(i->label); i->label = g_variant_dup_string(v, NULL); } else { g_variant_unref(i->at); i->at = g_variant_ref(v); }
    i->mod = now(); save(); return TRUE;
}
static const GDBusInterfaceVTable vt = { call, get, set, { 0 } };
static guint put(const char *path, const char *in) { return g_dbus_connection_register_object(bus, path, g_dbus_node_info_lookup_interface(node, in), &vt, NULL, NULL, NULL); }
static struct item *add(void) { struct item *i = g_new0(struct item, 1); i->path = g_strdup_printf(COL "/%u", next++); i->made = i->mod = now(); i->reg = put(i->path, I "Item"); all = g_list_append(all, i); return i; }
static void drop(struct item *i) { tell("ItemDeleted", i->path); g_dbus_connection_unregister_object(bus, i->reg); all = g_list_remove(all, i); g_free(i->path); g_free(i->label); g_free(i->type); g_variant_unref(i->at); g_bytes_unref(i->s); g_free(i); save(); }

// Locked, and somebody wants in: ask for the password once, and let them wait for the answer
struct guest { char *path, *in, *m; GVariant *a; GDBusMethodInvocation *r; };
static GList *queue; static int asked; static void load(void);
static void answered(GObject *o, GAsyncResult *res, gpointer d) {
    (void)d; g_subprocess_wait_finish(G_SUBPROCESS(o), res, NULL); g_clear_object(&door); asked = 1; int had = all != NULL; if (inhand()) { load(); if (had) save(); }
    GList *q = queue; queue = NULL; for (GList *l = q; l; l = l->next) { struct guest *g = l->data; call(bus, NULL, g->path, g->in, g->m, g->a, g->r, NULL); g_free(g->path); g_free(g->in); g_free(g->m); g_variant_unref(g->a); g_free(g); } g_list_free(q);
}
static int wait_(const char *path, const char *in, const char *m, GVariant *a, GDBusMethodInvocation *r) {
    if (!have) { int had = all != NULL; if (inhand()) { load(); if (had) save(); } } if (have || (asked && !door) || (strcmp(m, "Unlock") && strcmp(m, "SearchItems") && strcmp(m, "CreateItem"))) return 0;
    if (!door) { if (!(door = g_subprocess_new(G_SUBPROCESS_FLAGS_NONE, NULL, "thunder-offer", "unlock", NULL))) { asked = 1; return 0; } g_subprocess_wait_async(door, NULL, answered, NULL); }
    struct guest *g = g_new(struct guest, 1); g->path = g_strdup(path); g->in = g_strdup(in); g->m = g_strdup(m); g->a = g_variant_ref(a); g->r = r; queue = g_list_append(queue, g); return 1;
}
static void call(GDBusConnection *c, const char *who, const char *path, const char *in, const char *m, GVariant *a, GDBusMethodInvocation *r, gpointer d) {
    (void)c; (void)who; (void)d; awake(); if (wait_(path, in, m, a, r)) return; struct item *i = at(path); static guint ses; GVariant *o = NULL;
    if (!strcmp(m, "OpenSession")) {
        const char *how; g_variant_get(a, "(&sv)", &how, NULL);
        if (strcmp(how, "plain")) { g_dbus_method_invocation_return_dbus_error(r, "org.freedesktop.DBus.Error.NotSupported", "only plain"); return; }      // everybody falls back to this, and it never leaves the machine
        char *s = g_strdup_printf(ROOT "/session/%u", ++ses); put(s, I "Session"); o = g_variant_new("(vo)", g_variant_new_string(""), s); g_free(s);
    }
    else if (!strcmp(m, "CreateCollection")) o = g_variant_new("(oo)", COL, "/");
    else if (!strcmp(m, "ReadAlias")) o = g_variant_new("(o)", COL);
    else if (!strcmp(m, "SearchItems")) { GVariant *w = g_variant_get_child_value(a, 0); o = g_str_has_suffix(in, "Service") ? g_variant_new("(@ao@ao)", paths(w), g_variant_new_objv(NULL, 0)) : g_variant_new("(@ao)", paths(w)); g_variant_unref(w); }
    else if (!strcmp(m, "Unlock")) o = g_variant_new("(@aoo)", g_variant_get_child_value(a, 0), "/");
    else if (!strcmp(m, "Lock")) o = g_variant_new("(@aoo)", g_variant_new_objv(NULL, 0), "/");
    else if (!strcmp(m, "GetSecrets")) {
        GVariantBuilder b; GVariantIter *it; const char *p, *s; g_variant_builder_init(&b, G_VARIANT_TYPE("a{o(oayays)}")); g_variant_get(a, "(ao&o)", &it, &s);
        while (g_variant_iter_next(it, "&o", &p)) { struct item *k = at(p); if (k) g_variant_builder_add(&b, "{o@(oayays)}", p, secret(k, s)); }
        g_variant_iter_free(it); o = g_variant_new("(a{o(oayays)})", &b);
    }
    else if (!strcmp(m, "CreateItem")) {
        GVariant *p, *s, *w; gboolean over; const char *l = ""; g_variant_get(a, "(@a{sv}@(oayays)b)", &p, &s, &over); g_variant_lookup(p, I "Item.Label", "&s", &l); w = g_variant_lookup_value(p, I "Item.Attributes", G_VARIANT_TYPE("a{ss}")); if (!w) w = g_variant_ref_sink(g_variant_new_array(G_VARIANT_TYPE("{ss}"), NULL, 0));
        i = NULL; if (over) for (GList *g = all; g && !i; g = g->next) { struct item *k = g->data; if (fits(k, w) && g_variant_n_children(k->at) == g_variant_n_children(w)) i = k; }
        int fresh = !i; if (fresh) i = add(); g_free(i->label); i->label = g_strdup(l); if (i->at) g_variant_unref(i->at); i->at = w; take(i, s); save(); tell(fresh ? "ItemCreated" : "ItemChanged", i->path); o = g_variant_new("(oo)", i->path, "/"); g_variant_unref(p); g_variant_unref(s);
    }
    else if (!strcmp(m, "GetSecret") && i) { const char *s; g_variant_get(a, "(&o)", &s); o = g_variant_new("(@(oayays))", secret(i, s)); }
    else if (!strcmp(m, "SetSecret") && i) { GVariant *s = g_variant_get_child_value(a, 0); take(i, s); g_variant_unref(s); save(); }
    else if (!strcmp(m, "Delete")) { if (i) drop(i); o = g_variant_new("(o)", "/"); }
    g_dbus_method_invocation_return_value(r, o);
}
static void load(void) {
    char *t; gsize n; int old = 1; if (!g_file_get_contents(file, &t, &n, NULL)) return;
    if (n > 4 && !memcmp(t, "THS1", 4)) { old = 0; char *x = have ? (char *)unseal(mk, (guint8 *)t + 4, n - 4, &n) : NULL; g_free(t); if (!(t = x)) { have = 0; return; } }      // not ours to open: then nothing gets written over it either
    GVariant *v = g_variant_ref_sink(g_variant_new_from_data(G_VARIANT_TYPE("a(sa{ss}aystt)"), t, n, FALSE, g_free, t)), *k, *s; GVariantIter it; g_variant_iter_init(&it, v); char *l, *y; guint64 a, b;
    while (g_variant_iter_next(&it, "(s@a{ss}@aystt)", &l, &k, &s, &y, &a, &b)) { struct item *i = add(); i->label = l; i->at = k; i->s = g_variant_get_data_as_bytes(s); i->type = y; i->made = a; i->mod = b; g_variant_unref(s); }
    g_variant_unref(v); if (old) save();       // from before there was a lock
}
static void lost(GDBusConnection *c, const char *n, gpointer d) { (void)c; (void)n; (void)d; g_main_loop_quit(loop); }
int main(int argc, char **argv) {
    char *dir = g_build_filename(g_get_user_data_dir(), "thunder", NULL); g_mkdir_with_parents(dir, 0700); file = g_build_filename(dir, "secrets", NULL); kf = g_build_filename(dir, "key", NULL); rf = g_build_filename(g_get_user_runtime_dir(), "thunder-key", NULL); nf = g_build_filename(g_get_user_runtime_dir(), "thunder-next", NULL); kx = g_key_file_new(); g_key_file_load_from_file(kx, kf, G_KEY_FILE_NONE, NULL);
    if (argc > 1) return lockwork(argv[1]);
    if (!inhand() && (bare() || !g_file_test(kf, G_FILE_TEST_EXISTS))) { if (!have) dice(mk, 32); have = 1; settle(); }
    node = g_dbus_node_info_new_for_xml(xml, NULL); bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL); if (!node || !bus) return 1;
    loop = g_main_loop_new(NULL, FALSE); load(); put(ROOT, I "Service"); put(COL, I "Collection"); put(DEF, I "Collection");
    g_bus_own_name_on_connection(bus, "org.freedesktop.secrets", G_BUS_NAME_OWNER_FLAGS_NONE, NULL, lost, NULL, NULL); awake(); g_main_loop_run(loop); return 0;
}

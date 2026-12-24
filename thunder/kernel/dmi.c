// What the maker wrote down about this PC: whose it is, which board, which BIOS. The firmware leaves it in memory as SMBIOS tables, and programs look for it in /sys.
// Names are for everyone. Serial numbers only for root.
#include "k.h"
#include "loader.h"

void sys_data(const char *p, const void *d, u64 n, u16 mode); void sys_link(const char *p, const char *t); void sys_dir(const char *p);
#define ID "/sys/devices/virtual/dmi/id/"
static const u8 *T; static u32 tn, count; static u8 door[32]; static int doorn;

static int adds_up(const u8 *p, int n) { u8 s = 0; for (int i = 0; i < n; i++) s += p[i]; return !s; }
static u16 r16(const u8 *p) { return (u16)(p[0] | p[1] << 8); }
static u32 r32(const u8 *p) { return r16(p) | (u32)r16(p + 2) << 16; }
// The way in comes in two kinds, an old one and one for 64 bits
static int enter(const u8 *p) {
    if (!memcmp(p, "_SM3_", 5) && p[6] >= 24 && p[6] <= 32 && adds_up(p, p[6])) { u64 at = r32(p + 16) | (u64)r32(p + 20) << 32; if (!at || at >> 46) return 0; T = P2V(at); tn = MIN(r32(p + 12), 1u << 20); count = ~0u; doorn = p[6]; }
    else if (!memcmp(p, "_SM_", 4) && p[5] >= 30 && p[5] <= 32 && adds_up(p, p[5]) && !memcmp(p + 16, "_DMI_", 5) && adds_up(p + 16, 15)) { T = P2V((u64)r32(p + 24)); tn = r16(p + 22); count = r16(p + 28); doorn = p[5]; }
    else return 0;
    memcpy(door, p, (u64)doorn); return tn > 4;
}
static int find(void) {
    if (g_more.tables & 1) { if (g_more.smbios3 && enter(P2V(g_more.smbios3))) return 1; if (g_more.smbios && enter(P2V(g_more.smbios))) return 1; }
    for (int new = 1; new >= 0; new--) for (u64 a = 0xF0000; a < 0xFFFE0; a += 16) { const u8 *p = P2V(a); if (!memcmp(p, new ? "_SM3_" : "_SM_", new ? 5 : 4) && enter(p)) return 1; }
    return 0;
}
// One of them: a few bytes with numbers, then its words, then two zeros. Says how long all of that is, 0 when it runs off the end
static u32 whole(u32 at) { if (at + 6 > tn || T[at + 1] < 4) return 0; u32 i = at + T[at + 1]; while (i + 1 < tn && (T[i] || T[i + 1])) i++; return i + 1 < tn ? i + 2 - at : 0; }
static int word_of(u32 at, int off, char *o, int cap) {
    o[0] = 0; if (off >= T[at + 1]) return 0;
    int want = T[at + off], n = 0; u32 i = at + T[at + 1], end = at + whole(at); if (!want) return 0;
    while (--want && i < end) { while (i < end && T[i]) i++; i++; }
    while (i < end && T[i] && n < cap - 1) { char c = (char)T[i++]; o[n++] = c >= 32 && c < 127 ? c : '?'; }
    while (n && o[n - 1] == ' ') n--;
    o[n] = 0; return n;
}
static void put(const char *nm, const char *v, u16 mode) { char p[96], t[96]; snprintf(p, 96, ID "%s", nm); int n = snprintf(t, 96, "%s\n", v); sys_data(p, t, (u64)n, mode); }
static char alias[640];
static void tell(const char *k, const char *v) { u64 n = strlen(alias); n += (u64)snprintf(alias + n, sizeof alias - n, "%s", k); for (; *v && n < sizeof alias - 2; v++) if (*v > ' ' && *v < 127 && *v != ':') alias[n++] = *v; if (n < sizeof alias - 1) alias[n++] = ':'; alias[n] = 0; }

static const struct want { u8 type, off; u16 mode; const char *name, *al; } wants[] = {        // in the order the long name wants them
    { 0, 4, 0444, "bios_vendor", "bvn" }, { 0, 5, 0444, "bios_version", "bvr" }, { 0, 8, 0444, "bios_date", "bd" }, { 0, 0x14, 0444, "bios_release", "br" }, { 0, 0x16, 0444, "ec_firmware_release", "efr" },
    { 1, 4, 0444, "sys_vendor", "svn" }, { 1, 5, 0444, "product_name", "pn" }, { 1, 6, 0444, "product_version", "pvr" }, { 1, 7, 0400, "product_serial", 0 }, { 1, 8, 0400, "product_uuid", 0 }, { 1, 26, 0444, "product_family", 0 },
    { 2, 4, 0444, "board_vendor", "rvn" }, { 2, 5, 0444, "board_name", "rn" }, { 2, 6, 0444, "board_version", "rvr" }, { 2, 7, 0400, "board_serial", 0 }, { 2, 8, 0444, "board_asset_tag", 0 },
    { 3, 4, 0444, "chassis_vendor", "cvn" }, { 3, 5, 0444, "chassis_type", "ct" }, { 3, 6, 0444, "chassis_version", "cvr" }, { 3, 7, 0400, "chassis_serial", 0 }, { 3, 8, 0444, "chassis_asset_tag", 0 }, { 1, 25, 0444, "product_sku", "sku" },
};
static int value(const struct want *w, u32 at, char *v, int cap) {
    const u8 *s = T + at; v[0] = 0;
    if (w->type == 0 && w->off >= 0x14) return s[1] > w->off + 1 && s[w->off] != 255 ? snprintf(v, (u64)cap, "%u.%u", s[w->off], s[w->off + 1]) : 0;
    if (w->type == 3 && w->off == 5) return s[1] > 5 ? snprintf(v, (u64)cap, "%u", s[5] & 127) : 0;
    if (w->type == 1 && w->off == 8) {
        if (s[1] < 24) return 0;
        const u8 *u = s + 8; int same = 1; for (int i = 1; i < 16; i++) same &= u[i] == u[0]; if (same && (!u[0] || u[0] == 255)) return 0;
        return snprintf(v, (u64)cap, "%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x", r32(u), r16(u + 4), r16(u + 6), u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
    }
    return word_of(at, w->off, v, cap);
}

// QEMU's own notes for its guests. On a real PC there are none, and the folder stays empty.
static void notes(void) {
    sys_dir("/sys/firmware/qemu_fw_cfg");
    outw(0x510, 0); char s[5] = { 0 }; for (int i = 0; i < 4; i++) s[i] = (char)inb(0x511); if (strcmp(s, "QEMU")) return;
    outw(0x510, 1); u32 rev = 0; for (int i = 0; i < 4; i++) rev |= (u32)inb(0x511) << i * 8;
    char p[128], t[80], l[128]; int k = snprintf(t, 80, "%u\n", rev); sys_data("/sys/firmware/qemu_fw_cfg/rev", t, (u64)k, 0444);
    outw(0x510, 0x19); u32 n = 0; for (int i = 0; i < 4; i++) n = n << 8 | inb(0x511);
    for (u32 i = 0; i < n && i < 200; i++) {
        u8 e[64]; for (int j = 0; j < 64; j++) e[j] = inb(0x511); e[63] = 0; char *nm = (char *)e + 8; u32 z = (u32)e[0] << 24 | (u32)e[1] << 16 | (u32)e[2] << 8 | e[3], key = (u32)e[4] << 8 | e[5];
        snprintf(p, 128, "/sys/firmware/qemu_fw_cfg/by_key/%u/name", key); k = snprintf(t, 80, "%s\n", nm); sys_data(p, t, (u64)k, 0400);
        snprintf(p, 128, "/sys/firmware/qemu_fw_cfg/by_key/%u/size", key); k = snprintf(t, 80, "%u\n", z); sys_data(p, t, (u64)k, 0400);
        snprintf(p, 128, "/sys/firmware/qemu_fw_cfg/by_key/%u/key", key); k = snprintf(t, 80, "%u\n", key); sys_data(p, t, (u64)k, 0400);
        int up = 1; for (char *c = nm; *c; c++) up += *c == '/'; l[0] = 0; while (up--) strlcat(l, "../", 128); snprintf(p, 128, "by_key/%u", key); strlcat(l, p, 128); snprintf(p, 128, "/sys/firmware/qemu_fw_cfg/by_name/%s", nm); sys_link(p, l);
    }
}
void dmi_init(void) {
    sys_link("/sys/class/dmi/id", "../../devices/virtual/dmi/id"); sys_dir("/sys/firmware/dmi/tables"); sys_dir("/sys/firmware/dmi/entries"); notes();
    if (!find()) { sys_dir("/sys/devices/virtual/dmi/id"); kprintf("[dmi] this PC doesn't say who made it\n"); return; }
    u32 first[4] = { ~0u, ~0u, ~0u, ~0u }, end = 0; u16 *inst = kzalloc(256 * sizeof *inst); if (!inst) return;
    for (u32 at = 0, i = 0, n; i < count && (n = whole(at)); at += n, i++) {
        u8 ty = T[at]; if (ty < 4 && first[ty] == ~0u) first[ty] = at;
        char d[64], p[96], v[24]; snprintf(d, 64, "/sys/firmware/dmi/entries/%u-%u", ty, inst[ty]); snprintf(p, 96, "%s/raw", d); sys_data(p, T + at, n, 0400);
        const struct { const char *nm; u32 v; } f[] = { { "handle", r16(T + at + 2) }, { "length", T[at + 1] }, { "type", ty }, { "instance", inst[ty] }, { "position", i } };
        for (u64 j = 0; j < ARRLEN(f); j++) { snprintf(p, 96, "%s/%s", d, f[j].nm); int k = snprintf(v, 24, "%u\n", f[j].v); sys_data(p, v, (u64)k, 0400); }
        inst[ty]++; end = at + n; if (ty == 127) break;
    }
    kfree(inst); sys_data("/sys/firmware/dmi/tables/smbios_entry_point", door, (u64)doorn, 0400); sys_data("/sys/firmware/dmi/tables/DMI", T, end, 0400);
    char v[80], who[80] = "", what[80] = ""; strlcpy(alias, "dmi:", sizeof alias);
    for (u64 i = 0; i < ARRLEN(wants); i++) {
        const struct want *w = &wants[i]; if (first[w->type] == ~0u) { if (w->al) tell(w->al, ""); continue; }
        int n = value(w, first[w->type], v, 80); if (n) put(w->name, v, w->mode); if (w->al && (n || w->off < 0x14)) tell(w->al, v);
        if (!strcmp(w->name, "board_vendor")) strlcpy(who, v, 80); if (!strcmp(w->name, "board_name")) strlcpy(what, v, 80); if (!strcmp(w->name, "sys_vendor")) strlcpy(who, v, 80); if (!strcmp(w->name, "product_name")) strlcpy(what, v, 80);
    }
    u64 n = strlen(alias); alias[n] = '\n'; sys_data(ID "modalias", alias, n + 1, 0444); static char ev[660]; n = (u64)snprintf(ev, 660, "MODALIAS=%s", alias); sys_data(ID "uevent", ev, n, 0644); sys_link(ID "subsystem", "../../../../class/dmi");
    kprintf("[dmi] %s %s\n", who, what);
}

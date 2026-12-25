#include "th.h"
#include <glib-unix.h>
#include <grp.h>
#include <langinfo.h>
#include <locale.h>
#include <pwd.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/statvfs.h>

static GKeyFile *kf; static char *kp;
static void load(void) { if (kp) return; char *d = g_build_filename(g_get_user_config_dir(), "thunder", NULL); g_mkdir_with_parents(d, 0755); kp = g_build_filename(d, "settings", NULL); g_free(d); kf = g_key_file_new(); g_key_file_load_from_file(kf, kp, 0, NULL); }
char *th_get(const char *k, const char *def) { load(); g_key_file_load_from_file(kf, kp, 0, NULL); char *v = g_key_file_get_string(kf, "thunder", k, NULL); return v ? v : g_strdup(def); }
int th_num(const char *k, int def) { char *v = th_get(k, ""); int n = *v ? atoi(v) : def; g_free(v); return n; }
void th_set(const char *k, const char *v) { load(); g_key_file_load_from_file(kf, kp, 0, NULL); g_key_file_set_string(kf, "thunder", k, v); g_key_file_save_to_file(kf, kp, NULL); }
static void knock(GSimpleAction *a, GVariant *v, gpointer show) { (void)a; const char *p = g_variant_get_string(v, NULL); if (show && *p) ((void (*)(const char *))show)(p); }
void th_only(const char *name, const char *page, void (*show)(const char *page)) {
    static int once; if (once++) return;
    char *id = g_strdup_printf("dev.boltos.thunder.%s", name + 8); GApplication *a = g_application_new(id, G_APPLICATION_DEFAULT_FLAGS); GSimpleAction *s = g_simple_action_new("page", G_VARIANT_TYPE_STRING);
    g_signal_connect(s, "activate", G_CALLBACK(knock), (gpointer)show); g_action_map_add_action(G_ACTION_MAP(a), G_ACTION(s)); g_free(id);
    if (!g_application_register(a, NULL, NULL) || !g_application_get_is_remote(a)) return;
    g_action_group_activate_action(G_ACTION_GROUP(a), "page", g_variant_new_string(page ? page : "")); g_dbus_connection_flush_sync(g_application_get_dbus_connection(a), NULL, NULL);
    execlp("thunder-shell", "thunder-shell", "focus", name, NULL); exit(0);
}
void th_run(const char *cmd) { char *av[] = { "/bin/sh", "-c", (char *)cmd, NULL }; g_spawn_async(g_get_home_dir(), av, NULL, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL); }
char *th_out(const char *cmd) { char *o = NULL, *av[] = { "/bin/sh", "-c", (char *)cmd, NULL }; g_spawn_sync(NULL, av, NULL, G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &o, NULL, NULL, NULL); if (!o) return g_strdup(""); o[strcspn(o, "\n")] = 0; return o; }
GtkWidget *th_label(const char *s, const char *cls) { GtkWidget *l = gtk_label_new(s); gtk_label_set_xalign(GTK_LABEL(l), 0); if (cls) gtk_style_context_add_class(gtk_widget_get_style_context(l), cls); return l; }
GtkWidget *th_button(const char *s, const char *cls, void (*fn)(GtkWidget *, gpointer), gpointer d) { GtkWidget *b = gtk_button_new_with_label(s); if (cls) gtk_style_context_add_class(gtk_widget_get_style_context(b), cls); if (fn) g_signal_connect(b, "clicked", G_CALLBACK(fn), d); return b; }
GtkWidget *th_icon(const char *n, int px) { GtkWidget *i = gtk_image_new_from_icon_name(n, GTK_ICON_SIZE_BUTTON); gtk_image_set_pixel_size(GTK_IMAGE(i), px); return i; }
GObject *th_way(GAppInfo *a) {
    GAppLaunchContext *c = G_APP_LAUNCH_CONTEXT(gdk_display_get_app_launch_context(gdk_display_get_default())); const char *k = G_IS_DESKTOP_APP_INFO(a) ? g_desktop_app_info_get_categories(G_DESKTOP_APP_INFO(a)) : NULL; char *f = g_build_filename(g_get_user_runtime_dir(), "thunder-3d", NULL), *t = NULL;
    if (k && strstr(k, "Game;") && g_file_get_contents(f, &t, NULL, NULL)) { char **l = g_strsplit(t, "\n", 0); for (int i = 0; l[i]; i++) { char *e = strchr(l[i], '='); if (e) { *e = 0; g_app_launch_context_setenv(c, l[i], e + 1); } } g_strfreev(l); } g_free(t); g_free(f); return G_OBJECT(c);
}
int th_live(void) { return !access("/etc/thunder/live", F_OK); }
int th_usb(void) { return !access("/etc/thunder/usb", F_OK); }
int th_bare(void) { char *s = th_out("LC_ALL=C passwd -S"); int r = strstr(s, " NP ") != NULL; g_free(s); return r; }
int th_boss(void) {
    struct group *s = getgrnam("sudo"); struct passwd *p = getpwuid(getuid()); if (!s || !p) return 0; gid_t want = s->gr_gid, g[64]; int n = 64; if (getgrouplist(p->pw_name, p->pw_gid, g, &n) < 0) return 0;
    while (n--) if (g[n] == want) return 1; return 0;
}

// ---- which language. Runs before main, so every program gets it right without asking
const char *const th_langs[] = { "en_US", "English", "en_GB", "English (UK)", "de_DE", "Deutsch", "es_ES", "Español", "fr_FR", "Français", "it_IT", "Italiano", "nl_NL", "Nederlands", "pl_PL", "Polski", "pt_BR", "Português (Brasil)", "ja_JP", "日本語", "ko_KR", "한국어", "zh_CN", "简体中文", NULL };
const char *const th_keys[] = { "us", N_("English (US)"), "gb", N_("English (UK)"), "us(intl)", N_("English (US, with accents)"), "us(dvorak)", "Dvorak", "us(colemak)", "Colemak", "al", N_("Albanian"), "be", N_("Belgian"), "br", N_("Portuguese (Brazil)"), "bg", N_("Bulgarian"), "ca", N_("Canadian (French)"), "hr", N_("Croatian"), "cz", N_("Czech"), "dk", N_("Danish"), "nl", N_("Dutch"), "ee", N_("Estonian"), "fi", N_("Finnish"), "fr", N_("French"), "de", N_("German"), "gr", N_("Greek"),
    "hu", N_("Hungarian"), "is", N_("Icelandic"), "ie", N_("Irish"), "it", N_("Italian"), "jp", N_("Japanese"), "kr", N_("Korean"), "latam", N_("Spanish (Latin America)"), "lv", N_("Latvian"), "lt", N_("Lithuanian"), "no", N_("Norwegian"), "ir", N_("Persian"), "pl", N_("Polish"), "pt", N_("Portuguese"), "ro", N_("Romanian"), "ru", N_("Russian"), "rs(latin)", N_("Serbian"), "sk", N_("Slovak"), "si", N_("Slovenian"), "es", N_("Spanish"), "se", N_("Swedish"), "ch", N_("Swiss (German)"), "ch(fr)", N_("Swiss (French)"), "tr", N_("Turkish"), "ua", N_("Ukrainian"), NULL };
// pairs like those, in the order of your own alphabet
static int abc(const void *a, const void *b) { return g_utf8_collate(_(((const char *const *)a)[1]), _(((const char *const *)b)[1])); }
const char *const *th_abc(const char *const *p) { size_t n = 0; while (p[n]) n += 2; const char **v = g_new0(const char *, n + 1); memcpy(v, p, n * sizeof *v); qsort(v, n / 2, 2 * sizeof *v, abc); return v; }
static char tongue[16];
const char *th_lang(void) { return tongue[0] ? tongue : "en_US"; }
const char *th_keyof(const char *l) { static const char *const k[] = { "en_GB", "gb", "de_DE", "de", "es_ES", "es", "fr_FR", "fr", "it_IT", "it", "pl_PL", "pl", "pt_BR", "br", "ja_JP", "jp", "ko_KR", "kr", NULL }; for (int i = 0; k[i]; i += 2) if (!strcmp(k[i], l)) return k[i + 1]; return "us"; }
static void speak(const char *l) {
    char b[32]; g_strlcpy(tongue, l, sizeof tongue); if (tongue[0]) { g_snprintf(b, 32, "%s.UTF-8", tongue); g_setenv("LANG", b, TRUE); g_setenv("LANGUAGE", tongue, TRUE); g_unsetenv("LC_ALL"); }
    setlocale(LC_ALL, ""); bindtextdomain("thunder", "/usr/share/locale"); bind_textdomain_codeset("thunder", "UTF-8"); textdomain("thunder");
}
__attribute__((constructor)) static void hello(void) {
    char *v = th_get("language", ""), *s = *v ? g_strdup(v) : th_file("/etc/thunder/language"); g_strstrip(s); if (strlen(s) == 5 && s[2] == '_') speak(s); else speak(""); g_free(v); g_free(s);
}
void th_setlang(const char *l) { th_set("language", l); th_admin(NULL, NULL, NULL, "language", l, NULL); speak(l); if (!g_spawn_command_line_sync("/usr/lib/thunder/folders", NULL, NULL, NULL, NULL)) return; g_reload_user_special_dirs_cache(); }
// The keyboard, and a second one or "". Without a word from this person it's what the PC was set up with
void th_kbd(char **a, char **b) { char *k = th_get("keyboard", ""); if (*k) { *a = k; *b = th_get("keyboard2", ""); return; } g_free(k); k = th_file("/etc/thunder/keyboard"); char **v = g_strsplit(g_strstrip(k), ",", 2); *a = g_strdup(v[0] && *v[0] ? v[0] : "us"); *b = g_strdup(v[0] && v[1] ? v[1] : ""); g_strfreev(v); g_free(k); }
const char *th_keyname(const char *id) { for (int i = 0; th_keys[i]; i += 2) if (!strcmp(th_keys[i], id)) return _(th_keys[i + 1]); return id; }
// What labwc has to know before it starts: keys, pointer. It reads this file again when it's told to
void th_env(void) {
    char *d = g_build_filename(g_get_user_config_dir(), "labwc", NULL), *f = g_build_filename(d, "environment", NULL), *a, *b, *p = th_get("pointer", "24"); g_mkdir_with_parents(d, 0755); th_kbd(&a, &b); if (*b && th_num("keynow", 0)) { char *s = a; a = b; b = s; }
    char *t = g_strdup_printf("XKB_DEFAULT_LAYOUT=%s%s%s\nXKB_DEFAULT_RULES=%s\nXKB_DEFAULT_OPTIONS=%s\nXCURSOR_SIZE=%s\n", a, *b ? "," : "", b, th_num("sticky", 0) ? "thunder" : "evdev", th_num("sticky", 0) ? "thunder:sticky" : "", p); g_file_set_contents(f, t, -1, NULL); th_run("pkill -HUP -x labwc"); g_free(d); g_free(f); g_free(a); g_free(b); g_free(p); g_free(t);
}
static void setkbd(const char *a, const char *b) { char *s = *b ? g_strconcat(a, ",", b, NULL) : g_strdup(a); th_set("keyboard", a); th_set("keyboard2", b); th_set("keynow", "0"); th_admin(NULL, NULL, NULL, "keyboard", s, NULL); th_env(); g_free(s); }
// Greek or Russian keys can't type an address or a password, so those get English next to them, and lose it again if it was a slip
static int foreign(const char *k) { static const char *const f[] = { "bg", "gr", "ir", "ru", "ua", NULL }; return g_strv_contains(f, k); }
void th_setkeys(const char *k) { char *a, *b; th_kbd(&a, &b); const char *n = !strcmp(b, k) || (foreign(a) && !foreign(k) && !strcmp(b, "us")) ? "" : b; setkbd(k, !*n && foreign(k) ? "us" : n); g_free(a); g_free(b); }
void th_setkeys2(const char *k) { char *a, *b; th_kbd(&a, &b); setkbd(a, strcmp(a, k) ? k : ""); g_free(a); g_free(b); }
void th_swapkeys(void) { char *a, *b; th_kbd(&a, &b); if (*b) { th_set("keynow", th_num("keynow", 0) ? "0" : "1"); th_env(); } g_free(a); g_free(b); }

static gboolean mark(GtkWidget *w, cairo_t *c, gpointer col) {
    int s = MIN(gtk_widget_get_allocated_width(w), gtk_widget_get_allocated_height(w)); GdkRGBA k; if (!col || !gdk_rgba_parse(&k, col)) gtk_style_context_get_color(gtk_widget_get_style_context(w), gtk_widget_get_state_flags(w), &k);
    static const double p[][2] = { { 60, 4 }, { 18, 56 }, { 46, 56 }, { 38, 96 }, { 82, 40 }, { 53, 40 } };
    cairo_translate(c, (gtk_widget_get_allocated_width(w) - s) / 2., (gtk_widget_get_allocated_height(w) - s) / 2.); cairo_scale(c, s / 100., s / 100.); gdk_cairo_set_source_rgba(c, &k);
    for (int i = 0; i < 6; i++) cairo_line_to(c, p[i][0], p[i][1]);
    cairo_fill(c); return FALSE;
}
GtkWidget *th_mark(int px, const char *col) { GtkWidget *d = gtk_drawing_area_new(); gtk_widget_set_size_request(d, px, px); g_signal_connect(d, "draw", G_CALLBACK(mark), (gpointer)col); return d; }

static const char css[] =
"@define-color bg %s;@define-color sf %s;@define-color up %s;@define-color ln %s;@define-color fg %s;@define-color dim %s;@define-color ac %s;@define-color on %s;@define-color bar %s;"
".th, .th * { font-family: Inter; -gtk-icon-shadow:none; text-shadow:none; outline-style:solid; outline-width:1px; outline-offset:-2px; outline-color:mix(@ac,@bg,.45); }"
"window.th { background-color:@bg; color:@fg; font-size:10.5pt; }"
"window.clear { background-color:transparent; }"
".th label { color:inherit; } .th .dim { color:@dim; } .th .h1 { font-size:20pt; font-weight:600; } .th .h2 { font-size:12.5pt; font-weight:600; } .th .mono, .th .mono * { font-family:\"JetBrains Mono\"; font-size:9pt; } .th .err { color:#e5675f; } .th .ok { color:#6fbf73; }"
".th .face { font-size:44pt; font-weight:600; } .th .date { font-size:12pt; color:mix(@dim,@fg,.3); } .th .who { font-size:12pt; font-weight:500; }"
".th button { background-image:none; background-color:@up; color:@fg; border:1px solid @ln; border-radius:5px; box-shadow:none; padding:6px 14px; min-height:20px; min-width:0; }"
".th button:hover { background-color:mix(@up,@fg,.07); } .th button:active, .th button:checked { background-color:mix(@up,@fg,.13); } .th button:disabled { color:mix(@fg,@bg,.6); }"
".th button.main { background-color:@ac; color:@on; border-color:@ac; font-weight:600; } .th button.main:hover { background-color:mix(@ac,#ffffff,.14); } .th button.main:disabled { background-color:@up; color:@dim; border-color:@ln; }"
".th button.flat { background-color:transparent; border-color:transparent; } .th button.flat:hover { background-color:@up; } .th button.warn { background-color:#b3413a; border-color:#b3413a; color:#fff; }"
".th entry { background-image:none; background-color:@sf; color:@fg; border:1px solid @ln; border-radius:5px; box-shadow:none; padding:6px 10px; min-height:22px; caret-color:@ac; } .th entry:focus { border-color:@ac; } .th entry selection { background-color:@ac; color:@on; } .th entry:not(:focus) selection { background-color:transparent; color:@fg; }"
".th separator { background-color:@ln; min-width:1px; min-height:1px; }"
".th list, .th scrolledwindow, .th viewport, .th flowbox, .th stack { background-color:transparent; border:none; } .th row { color:@fg; padding:0; border-radius:5px; background-image:none; } .th row:hover { background-color:@sf; } .th row:selected { background-color:@up; color:@fg; }"
".th .card { background-color:@sf; border:1px solid @ln; border-radius:6px; padding:14px 16px; } .th .card row { padding:0; }"
".th scale trough { background-image:none; background-color:@up; border:none; border-radius:2px; min-height:4px; } .th scale highlight { background-image:none; background-color:@ac; border:none; border-radius:2px; } .th scale slider { background-image:none; background-color:@fg; border:none; box-shadow:none; border-radius:7px; min-width:14px; min-height:14px; margin:-5px; }"
".th progressbar trough { background-image:none; background-color:@up; border:none; border-radius:2px; min-height:6px; } .th progressbar progress { background-image:none; background-color:@ac; border:none; border-radius:2px; min-height:6px; }"
".th switch { background-image:none; background-color:@up; border:1px solid @ln; border-radius:11px; min-height:20px; font-size:1px; color:transparent; } .th switch:checked { background-color:@ac; border-color:@ac; } .th switch slider { background-image:none; background-color:@fg; border:none; box-shadow:none; border-radius:9px; min-width:18px; min-height:18px; margin:1px; } .th switch:checked slider { background-color:@on; }"
".th entry:disabled, .th switch:disabled, .th radiobutton:disabled, .th checkbutton:disabled, .th scale:disabled, .th combobox:disabled { opacity:.45; } .th radio, .th check { background-image:none; background-color:@sf; border:1px solid @dim; box-shadow:none; color:@on; } .th radio:checked, .th check:checked { background-color:@ac; border-color:@ac; }"
".th combobox { -GtkComboBox-appears-as-list:false; } .th combobox button { padding:1px 6px 1px 4px; } .th scrollbar { background-color:transparent; border:none; } .th scrollbar slider { background-color:@ln; border:none; border-radius:3px; min-width:6px; min-height:6px; } .th scrollbar.vertical slider { min-height:24px; } .th scrollbar.horizontal slider { min-width:24px; }"
".side { background-color:@sf; border-right:1px solid @ln; padding:10px 8px; } .side row { padding:7px 10px; margin:1px 0; } .side row:selected { background-color:@up; } .people row { padding:7px 10px; margin:1px 0; } "
// the panel
".bar { background-color:@bar; border-top:1px solid @ln; color:@fg; } .bar button { background-color:transparent; border:none; border-radius:0; padding:0 9px; min-height:35px; border-bottom:2px solid transparent; font-size:9.5pt; } .bar button:hover { background-color:@sf; } .bar button.on { background-color:@up; border-bottom-color:@ac; } .bar button.open { border-bottom-color:@ln; } .bar .mark { padding:0 12px; } .bar .mono { padding:0 7px; }"
".pop { background-color:@bg; border:1px solid @ln; border-radius:7px; color:@fg; } .pop .foot { background-color:@sf; border-top:1px solid @ln; border-radius:0 0 6px 6px; padding:6px 5px; } .pop .foot button { padding:4px 9px; }"
".th .tiny { color:@dim; font-size:8.5pt; } .th .b { font-weight:600; } .th .found { color:@ac; } .th button.line { padding:7px 10px; } .th button.line.on { background-color:@up; }"
".th .tight { padding:4px; } .th button.pick { padding:12px; } .th button.pick:hover { border-color:@ac; background-color:@up; }"
".th .big { font-size:34pt; font-weight:300; } .th button.tool { padding:5px 8px; } .th button.key { font-size:13pt; padding:0; min-height:44px; } .th .strike { text-decoration:line-through; color:@dim; } .th button.day { background-color:transparent; border:1px solid transparent; border-top-color:@ln; border-radius:0; padding:5px 8px; } .th button.day:hover { background-color:@sf; } .th button.day.on { background-color:@up; border-radius:5px; } .th button.day.today label:first-child { color:@ac; font-weight:700; } .th .dot { color:@ac; }"
".th textview, .th textview text { background-color:@bg; color:@fg; caret-color:@ac; font-size:11pt; } .th textview text selection { background-color:@ac; color:@on; } .th spinbutton { background-image:none; background-color:@sf; color:@fg; border:1px solid @ln; border-radius:5px; box-shadow:none; } .th spinbutton button { border:none; background-color:transparent; border-radius:0; padding:0 6px; } .th spinbutton entry { border:none; background-color:transparent; }"
".th stackswitcher button { border-radius:0; } .th stackswitcher button:first-child { border-radius:5px 0 0 5px; } .th stackswitcher button:last-child { border-radius:0 5px 5px 0; } .th .tools { background-color:@sf; border-bottom:1px solid @ln; padding:6px 8px; } .th .under { background-color:@sf; border-top:1px solid @ln; padding:10px 14px; } .th treeview { background-color:@bg; color:@fg; } .th treeview:selected { background-color:@up; color:@fg; } .th treeview header button { border:none; border-bottom:1px solid @ln; border-radius:0; background-color:@sf; padding:4px 8px; } .th .paper { background-color:#fff; border:1px solid @ln; }"
".app { padding:7px 8px; } .cats { border-right:1px solid @ln; padding:6px; } .cats row { padding:6px 10px; } .th flowboxchild { border:2px solid transparent; border-radius:6px; padding:2px; } .th flowboxchild:selected { background-color:transparent; border-color:@ac; } .note { background-color:@bg; border:1px solid @ln; border-radius:5px; padding:10px 14px; color:@fg; }"
".th label.today { background-color:@ac; color:@on; border-radius:4px; font-weight:600; }";

static const struct { const char *n, *d, *l; } acc[] = { { "amber", "#f2b63c", "#b87900" }, { "blue", "#6aa5f0", "#2467b8" }, { "green", "#7dbd7c", "#3a7d3c" }, { "red", "#e8776b", "#bd4338" }, { "grey", "#b9c0cc", "#525b69" } };
static const char *accent(int light) { char *a = th_get("accent", "amber"); const char *r = light ? acc[0].l : acc[0].d; for (unsigned i = 0; i < G_N_ELEMENTS(acc); i++) if (!strcmp(acc[i].n, a)) r = light ? acc[i].l : acc[i].d; g_free(a); return r; }
static char *sheet(void) {
    char *m = th_get("mode", "dark"), *r; int l = !strcmp(m, "light"), hc = th_num("contrast", 0); g_free(m);
    if (l) r = g_strdup_printf(css, hc ? "#ffffff" : "#f5f5f3", "#ffffff", hc ? "#dcdcdc" : "#e8e8e4", hc ? "#000000" : "#d0d0ca", hc ? "#000000" : "#1e2127", hc ? "#262626" : "#656c79", accent(1), "#ffffff", hc ? "#ffffff" : "#ecece8");
    else r = g_strdup_printf(css, hc ? "#000000" : "#16181d", hc ? "#000000" : "#1d2026", hc ? "#333333" : "#282c35", hc ? "#ffffff" : "#343944", hc ? "#ffffff" : "#e4e7ec", hc ? "#e0e0e0" : "#8d95a3", accent(0), hc ? "#000000" : "#1a1405", hc ? "#000000" : "#111317");
    return r;
}
void th_style(void) { static GtkCssProvider *p; if (!p) { p = gtk_css_provider_new(); gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(p), GTK_STYLE_PROVIDER_PRIORITY_USER + 10); } char *s = sheet(); GError *e = NULL; if (!gtk_css_provider_load_from_data(p, s, -1, &e)) g_printerr("style: %s\n", e->message); g_free(s); }

// What labwc wants to know, out of our settings. A file you wrote yourself stays yours
void th_rc(void) {
    char *dir = g_build_filename(g_get_user_config_dir(), "labwc", NULL), *f = g_build_filename(dir, "rc.xml", NULL), *old = th_file(f), *big = th_get("text", "1.0"), sp[G_ASCII_DTOSTR_BUF_SIZE], sc[G_ASCII_DTOSTR_BUF_SIZE]; g_mkdir_with_parents(dir, 0755);
    static const char head[] = "<?xml version=\"1.0\"?>\n<!-- Settings writes this. Take this line out and it leaves the file to you. -->\n"; g_ascii_formatd(sp, sizeof sp, "%.2f", CLAMP(th_num("speed", 0), -100, 100) / 100.); g_ascii_formatd(sc, sizeof sc, "%.2f", CLAMP(th_num("wheel", 100), 25, 400) / 100.);
    int z = (int)(10 * CLAMP(g_ascii_strtod(big, NULL), 1, 3) + .5); char *t = g_strdup_printf("%s<labwc_config>\n  <theme><font place=\"ActiveWindow\"><size>%d</size></font><font place=\"InactiveWindow\"><size>%d</size></font><font place=\"MenuItem\"><size>%d</size></font><font place=\"OnScreenDisplay\"><size>%d</size></font></theme>\n  <keyboard>\n    <repeatDelay>%d</repeatDelay>\n    <repeatRate>%d</repeatRate>\n    <numlock>%s</numlock>\n  </keyboard>\n  <libinput>\n    <device category=\"default\">\n      <pointerSpeed>%s</pointerSpeed>\n      <accelProfile>%s</accelProfile>\n      <naturalScroll>%s</naturalScroll>\n      <leftHanded>%s</leftHanded>\n      <scrollFactor>%s</scrollFactor>\n    </device>\n  </libinput>\n</labwc_config>\n",
        head, z, z, z, z, 1100 - CLAMP(th_num("keydelay", 5), 1, 9) * 100, CLAMP(th_num("keyrate", 25), 5, 60), th_num("numlock", 1) ? "on" : "off", sp, th_num("accel", 1) ? "adaptive" : "flat", th_num("natural", 0) ? "yes" : "no", th_num("lefty", 0) ? "yes" : "no", sc);
    if (!*old || g_str_has_prefix(old, head)) g_file_set_contents(f, t, -1, NULL); th_run("pkill -HUP -x labwc"); g_free(t); g_free(big); g_free(old); g_free(f); g_free(dir);
}
// Dark or light, one accent, everywhere: GTK apps through gsettings, window borders through labwc
static void lines(GString *t, const char *const *k, const char *v) { for (; *k; k++) g_string_append_printf(t, "%s: %s\n", *k, v); }
void th_apply(void) {
    char *m = th_get("mode", "dark"); int l = !strcmp(m, "light"), hc = th_num("contrast", 0); g_free(m); const char *a = accent(l);
    char *c = g_strdup_printf("gsettings set org.gnome.desktop.interface gtk-theme %s; gsettings set org.gnome.desktop.interface color-scheme %s; gsettings set org.gnome.desktop.interface icon-theme %s", hc ? l ? "HighContrast" : "HighContrastInverse" : l ? "Thunder-Light" : "Thunder", l ? "prefer-light" : "prefer-dark", l ? "Papirus" : "Papirus-Dark"); g_free(th_out(c)); g_free(c);
    char *d = g_build_filename(g_get_user_config_dir(), "labwc", NULL); g_mkdir_with_parents(d, 0755); char *f = g_build_filename(d, "themerc-override", NULL);
    GString *t = g_string_new(NULL); g_string_append_printf(t, "magnifier.border.color: %s\nsnapping.overlay.region.bg.color: %s30\nsnapping.overlay.edge.bg.color: %s30\nosd.window-switcher.item.active.border.color: %s\n", a, a, a, a);
    if (l) g_string_append(t, "window.active.title.bg.color: #ffffff\nwindow.inactive.title.bg.color: #f0f0ed\nwindow.active.label.text.color: #1e2127\nwindow.inactive.label.text.color: #8a909b\nwindow.active.border.color: #b9b9b2\nwindow.inactive.border.color: #d0d0ca\nwindow.active.button.unpressed.image.color: #3b414c\nwindow.inactive.button.unpressed.image.color: #9aa0aa\nmenu.items.bg.color: #ffffff\nmenu.items.text.color: #1e2127\nmenu.items.active.bg.color: #e8e8e4\nmenu.items.active.text.color: #1e2127\nmenu.border.color: #d0d0ca\nosd.bg.color: #ffffff\nosd.label.text.color: #1e2127\nosd.border.color: #d0d0ca\n");
    if (hc) {
        static const char *const back[] = { "window.active.title.bg.color", "window.inactive.title.bg.color", "menu.items.bg.color", "osd.bg.color", NULL }, *const faint[] = { "window.inactive.label.text.color", "window.inactive.button.unpressed.image.color", NULL };
        static const char *const ink[] = { "window.active.border.color", "window.inactive.border.color", "window.active.label.text.color", "window.active.button.unpressed.image.color", "menu.items.text.color", "menu.items.active.text.color", "menu.border.color", "osd.border.color", "osd.label.text.color", NULL };
        lines(t, back, l ? "#ffffff" : "#000000"); lines(t, ink, l ? "#000000" : "#ffffff"); lines(t, faint, l ? "#505050" : "#b0b0b0");
    }
    g_file_set_contents(f, t->str, -1, NULL); g_string_free(t, TRUE); g_free(f); g_free(d); th_run("pkill -HUP -x labwc"); th_style();
}

// ---- for the small everyday programs
void th_child(gpointer d) { (void)d; prctl(PR_SET_PDEATHSIG, SIGTERM); }
// told to quit: say no to any question that's still open, then go
static gboolean asked(gpointer d) {
    (void)d; int open = 0; GList *l = gtk_window_list_toplevels();
    for (GList *i = l; i; i = i->next) if (GTK_IS_DIALOG(i->data) && gtk_widget_get_visible(i->data)) { gtk_dialog_response(GTK_DIALOG(i->data), GTK_RESPONSE_CANCEL); open = 1; }
    g_list_free(l); if (open) g_timeout_add(100, asked, NULL); else gtk_main_quit(); return FALSE;
}
GtkWidget *th_window(const char *name, const char *title, const char *icon, int w, int h) {
    g_set_prgname(name); th_only(name, NULL, NULL); th_style(); GtkWidget *v = gtk_window_new(GTK_WINDOW_TOPLEVEL); gtk_window_set_title(GTK_WINDOW(v), title); th_class(v, "th", 1); gtk_window_set_default_size(GTK_WINDOW(v), w, h); gtk_window_set_icon_name(GTK_WINDOW(v), icon);
    g_signal_connect(v, "destroy", G_CALLBACK(gtk_main_quit), NULL); g_unix_signal_add(SIGTERM, asked, NULL); return v;
}
GtkWidget *th_box(int tall, int gap, int margin) { GtkWidget *b = gtk_box_new(tall ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL, gap); if (margin) g_object_set(b, "margin", margin, NULL); return b; }
GtkWidget *th_add(GtkWidget *b, GtkWidget *w, int grow) { gtk_box_pack_start(GTK_BOX(b), w, grow, grow, 0); return w; }
GtkWidget *th_end(GtkWidget *b, GtkWidget *w) { gtk_box_pack_end(GTK_BOX(b), w, 0, 0, 0); return w; }
GtkWidget *th_scroll(GtkWidget *w) { GtkWidget *s = gtk_scrolled_window_new(NULL, NULL); gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(s), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC); gtk_container_add(GTK_CONTAINER(s), w); return s; }
GtkWidget *th_tool(const char *icon, const char *tip, void (*fn)(GtkWidget *, gpointer), gpointer d) { GtkWidget *b = gtk_button_new(); gtk_container_add(GTK_CONTAINER(b), th_icon(icon, 16)); th_class(b, "flat", 1); th_class(b, "tool", 1); gtk_widget_set_tooltip_text(b, tip); if (fn) g_signal_connect(b, "clicked", G_CALLBACK(fn), d); return b; }
void th_class(GtkWidget *w, const char *c, int on) { GtkStyleContext *s = gtk_widget_get_style_context(w); if (on) gtk_style_context_add_class(s, c); else gtk_style_context_remove_class(s, c); }
char *th_data(const char *f) { char *d = g_build_filename(g_get_user_data_dir(), "thunder", NULL); g_mkdir_with_parents(d, 0755); char *r = g_build_filename(d, f, NULL); g_free(d); return r; }
// Half the world writes 1,234.5 and the other half 1.234,5, and both halves paste. The later mark of two starts the small part.
// One alone does as well, unless it's the other half's and has exactly three digits behind it
const char *th_dot(void) { const char *d = localeconv()->decimal_point; return d && *d == ',' ? "," : "."; }
static int gap(const char *s) { return *s == ' ' || *s == '\'' ? 1 : g_str_has_prefix(s, "\u00a0") ? 2 : g_str_has_prefix(s, "\u202f") || g_str_has_prefix(s, "’") ? 3 : 0; }
static int three(const char *s) { return g_ascii_isdigit(s[0]) && g_ascii_isdigit(s[1]) && g_ascii_isdigit(s[2]) && !g_ascii_isdigit(s[3]); }
int th_digits(const char **s, double *v) {
    const char *a = *s, *p = a; char d = *th_dot(), last = 0, m; int nd = 0, no = 0, n = 0, g = 0, seen = 0, ok = 1;
    for (int k; g_ascii_isdigit(*p) || *p == '.' || *p == ',' || (p > a && g_ascii_isdigit(p[-1]) && (k = gap(p)) && three(p + k)); p += k) { k = MAX(gap(p), 1); if (*p == '.' || *p == ',') { last = *p; if (*p == d) nd++; else no++; } }
    const char *x = nd ? NULL : memchr(a, d == ',' ? '.' : ',', (size_t)(p - a)); m = nd && no ? last : nd == 1 ? d : no == 1 && !(x > a && x - a < 4 && *a != '0' && three(x + 1)) ? last : 0;
    GString *t = g_string_new(NULL); for (const char *q = a; q < p; q++) { if (g_ascii_isdigit(*q)) { g_string_append_c(t, *q); n++; g++; } else if (*q == m) { if (seen++) ok = 0; g_string_append_c(t, '.'); } else if (*q == '.' || *q == ',') { if (seen || !g || g > 3 || !three(q + 1)) ok = 0; g = 0; } }
    if (*p == 'e' && (g_ascii_isdigit(p[1]) || (strchr("+-", p[1]) && p[1] && g_ascii_isdigit(p[2])))) { const char *q = p++; while (g_ascii_isdigit(*++p)) ; g_string_append_len(t, q, p - q); }
    *v = g_ascii_strtod(t->str, NULL); g_string_free(t, TRUE); *s = p; return ok && n;
}
char *th_docs(const char *f) { const char *d = g_get_user_special_dir(G_USER_DIRECTORY_DOCUMENTS); char *b = d ? g_strdup(d) : g_build_filename(g_get_home_dir(), "Documents", NULL); g_mkdir_with_parents(b, 0755); char *r = g_build_filename(b, f, NULL); g_free(b); return r; }
// A question, or something to say. Everything that pops up over a window comes from here
static void reply(GtkWidget *w, gpointer r) { gtk_dialog_response(GTK_DIALOG(gtk_widget_get_toplevel(w)), GPOINTER_TO_INT(r)); }
// Its window has to be on the screen first, or the panel takes the question for a window of its own
static gboolean bored(gpointer n) { ++*(int *)n; return TRUE; }
static void there(GtkWidget *win) { GdkFrameClock *k = win && gtk_widget_get_mapped(win) ? gtk_widget_get_frame_clock(win) : NULL; int n = 0; if (!k || gdk_frame_clock_get_frame_counter(k) > 0) return; guint t = g_timeout_add(20, bored, &n); while (n < 75 && gdk_frame_clock_get_frame_counter(k) < 1) gtk_main_iteration(); g_source_remove(t); }
GtkWidget *th_dialog(GtkWidget *win, const char *q, const char *sub, const char *other, const char *no, const char *yes, GtkWidget **in) {
    there(win);
    GtkWidget *d = gtk_dialog_new(), *a = gtk_dialog_get_content_area(GTK_DIALOG(d)), *b = th_box(1, 18, 24), *v = th_add(b, th_box(1, 8, 0), 1), *f = th_add(b, th_box(0, 8, 0), 0), *k; th_class(d, "th", 1); gtk_window_set_modal(GTK_WINDOW(d), TRUE); gtk_window_set_resizable(GTK_WINDOW(d), FALSE);
    if (win) { gtk_window_set_transient_for(GTK_WINDOW(d), GTK_WINDOW(win)); gtk_window_set_title(GTK_WINDOW(d), gtk_window_get_title(GTK_WINDOW(win))); } gtk_container_set_border_width(GTK_CONTAINER(a), 0); gtk_box_set_spacing(GTK_BOX(a), 0); th_add(a, b, 1); gtk_widget_set_size_request(b, 400, -1);
    th_add(v, th_wrap(q, "h2", 42), 0); if (sub) th_add(v, th_wrap(sub, "dim", 52), 0); if (in) *in = v; if (other) th_add(f, th_button(other, "flat", reply, GINT_TO_POINTER(GTK_RESPONSE_REJECT)), 0);
    k = th_end(f, th_button(yes, "main", reply, GINT_TO_POINTER(GTK_RESPONSE_ACCEPT))); if (no) th_end(f, th_button(no, NULL, reply, GINT_TO_POINTER(GTK_RESPONSE_CANCEL))); gtk_widget_show_all(b); gtk_widget_set_can_default(k, TRUE); gtk_window_set_default(GTK_WINDOW(d), k); gtk_widget_grab_focus(k); return d;
}
int th_wait(GtkWidget *d) { int r = gtk_dialog_run(GTK_DIALOG(d)); gtk_widget_destroy(d); return r == GTK_RESPONSE_ACCEPT ? 1 : r == GTK_RESPONSE_REJECT ? 2 : 0; }
int th_ask(GtkWidget *win, const char *q, const char *sub, const char *yes) { return th_wait(th_dialog(win, q, sub, NULL, _("Cancel"), yes, NULL)); }
void th_say(GtkWidget *win, const char *t) { th_wait(th_dialog(win, t, NULL, NULL, NULL, _("Close"), NULL)); }
void th_empty(GtkWidget *b) { GList *l = gtk_container_get_children(GTK_CONTAINER(b)); for (GList *i = l; i; i = i->next) gtk_widget_destroy(i->data); g_list_free(l); }

// ---- pages made of cards made of rows
GtkWidget *th_wrap(const char *s, const char *cls, int n) { GtkWidget *l = th_label(s, cls); gtk_label_set_line_wrap(GTK_LABEL(l), TRUE); gtk_label_set_line_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR); gtk_label_set_max_width_chars(GTK_LABEL(l), n); return l; }
GtkWidget *th_card(GtkWidget *p, const char *t) { if (t) gtk_widget_set_margin_top(th_add(p, th_label(t, "h2"), 0), 6); GtkWidget *b = th_box(1, 14, 0); th_class(b, "card", 1); return th_add(p, b, 0); }
GtkWidget *th_row(GtkWidget *c, const char *name, const char *sub, GtkWidget *w) {
    GtkWidget *h = th_box(0, 20, 0), *v = th_box(1, 2, 0); if (name) th_add(v, th_wrap(name, NULL, 40), 0); if (sub) th_add(v, th_wrap(sub, "dim", 48), 0); gtk_widget_set_valign(v, GTK_ALIGN_CENTER);
    th_add(h, v, 1); if (w) { gtk_widget_set_valign(w, GTK_ALIGN_CENTER); th_end(h, w); } return th_add(c, h, 0);
}
struct sw { void (*f)(int, gpointer); gpointer d; }; struct cb { void (*f)(const char *, gpointer); gpointer d; };
static void swon(GtkSwitch *s, GParamSpec *p, gpointer d) { (void)p; struct sw *w = d; if (w->f && !g_object_get_data(G_OBJECT(s), "hush")) w->f(gtk_switch_get_active(s), w->d); }
static void loose(gpointer d, GClosure *c) { (void)c; g_free(d); }
GtkWidget *th_switch(int on, void (*f)(int, gpointer), gpointer d) { GtkWidget *s = gtk_switch_new(); struct sw *w = g_new(struct sw, 1); w->f = f; w->d = d; gtk_switch_set_active(GTK_SWITCH(s), on); g_signal_connect_data(s, "notify::active", G_CALLBACK(swon), w, loose, 0); gtk_widget_set_valign(s, GTK_ALIGN_CENTER); return s; }
void th_flip(GtkWidget *s, int on) { g_object_set_data(G_OBJECT(s), "hush", s); gtk_switch_set_active(GTK_SWITCH(s), on); g_object_set_data(G_OBJECT(s), "hush", NULL); }
// The list closes before anybody hears about it. Some answers open a window, and it would hang around behind that
struct heard { GtkWidget *b; struct cb c; char *id; };
static gboolean cbtell(gpointer d) { struct heard *h = d; if (gtk_widget_get_parent(h->b)) h->c.f(h->id, h->c.d); g_object_unref(h->b); g_free(h->id); g_free(h); return FALSE; }
static void cbgo(GtkComboBox *b, gpointer d) { const char *id = gtk_combo_box_get_active_id(b); if (!id || g_object_get_data(G_OBJECT(b), "hush")) return; struct heard *h = g_new(struct heard, 1); h->b = g_object_ref(GTK_WIDGET(b)); h->c = *(struct cb *)d; h->id = g_strdup(id); g_idle_add(cbtell, h); }
// Taken by a person or by the system: mail, games, video.. The stick's own "user" stays behind on the stick, so that one's free
int th_taken(const char *u) { return !(th_live() && !strcmp(u, "user")) && (getpwnam(u) || getgrnam(u)); }
// A name to sign in with, out of a real one: Olga from Ольга. Nothing to go by, as in 花子? Then it's "me"
char *th_login(const char *name) {
    static const char cy[] = "a b v g d e zh z i i k l m n o p r s t u f kh ts ch sh shch - y - e yu ya", gr[] = "a v g d e z i th i k l m n x o p r s s t y f ch ps o"; static char **c, **g; if (!c) { c = g_strsplit(cy, " ", -1); g = g_strsplit(gr, " ", -1); }
    char *l = g_utf8_strdown(name, -1), *n = g_utf8_normalize(l, -1, G_NORMALIZE_ALL); GString *o = g_string_new(NULL); if (!n) n = g_strdup("");
    for (const char *p = n; *p && !(*p == ' ' && o->len); p = g_utf8_next_char(p)) {
        gunichar u = g_utf8_get_char(p); char b[8] = "", *a; b[g_unichar_to_utf8(u, b)] = 0; a = u >= 0x430 && u < 0x450 ? g_strdup(c[u - 0x430]) : u >= 0x3b1 && u < 0x3ca ? g_strdup(g[u - 0x3b1]) : u == 0x456 ? g_strdup("i") : u == 0x454 ? g_strdup("ye") : u == 0x491 ? g_strdup("g") : g_str_to_ascii(b, "C");
        for (char *s = a; *s; s++) if (g_ascii_isalnum(*s) && o->len < 31) g_string_append_c(o, g_ascii_tolower(*s));
        g_free(a);
    }
    if (g_ascii_isdigit(*o->str)) *o->str = 'u'; if (!o->len && *g_strstrip(l)) g_string_append(o, "me"); g_free(l); g_free(n);
    gsize z = o->len; for (int i = 2; z && th_taken(o->str); i++) { g_string_truncate(o, MIN(z, 28)); g_string_append_printf(o, "%d", i); } return g_string_free(o, FALSE);
}
// A list that drops down, with room between the lines
GtkWidget *th_drop(void) { GtkWidget *b = gtk_combo_box_text_new(); GList *l = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(b)); if (l) g_object_set(l->data, "ypad", 2, "xpad", 6, NULL); g_list_free(l); return b; }
GtkWidget *th_combo(const char *const *o, const char *now, void (*f)(const char *, gpointer), gpointer d) { GtkWidget *b = th_drop(); struct cb *c = g_new(struct cb, 1); c->f = f; c->d = d; for (int i = 0; o && o[i]; i += 2) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(b), o[i], *o[i + 1] ? _(o[i + 1]) : ""); if (now) gtk_combo_box_set_active_id(GTK_COMBO_BOX(b), now); gtk_widget_set_size_request(b, 164, -1); g_signal_connect_data(b, "changed", G_CALLBACK(cbgo), c, loose, 0); return b; }
void th_pick(GtkWidget *b, const char *id) { g_object_set_data(G_OBJECT(b), "hush", b); gtk_combo_box_set_active_id(GTK_COMBO_BOX(b), id); g_object_set_data(G_OBJECT(b), "hush", NULL); }

// ---- the kernel, and root
char *th_file(const char *p) { char *t = NULL; return g_file_get_contents(p, &t, NULL, NULL) ? t : g_strdup(""); }
#ifndef KERN
#define KERN "/sys/kernel/thunder"
#endif
char *th_kern(const char *n) { char *t = NULL, *p = g_build_filename(KERN, n, NULL); int ok = g_file_get_contents(p, &t, NULL, NULL); g_free(p); return ok ? t : NULL; }
char *th_stick(char **f, char **sub) {
    char *s = g_format_size(g_ascii_strtoull(f[1], NULL, 10)), *b = f[2] && *f[2] ? g_path_get_basename(f[2]) : NULL; struct statvfs v; int ro = b && !statvfs(f[2], &v) && (v.f_flag & ST_RDONLY); char *t = b ? g_strdup_printf("%s, %s", f[0], s) : g_strdup(s); *sub = !b ? g_strdup_printf(_("%s, ThunderOS can't read it"), t) : ro ? g_strdup_printf(_("%s, only for reading"), t) : g_strdup(t); g_free(t); g_free(s);
    if (b && g_str_has_prefix(b, "USB stick")) { char *n = g_strconcat(_("USB stick"), b + 9, NULL); g_free(b); b = n; } return b ? b : g_strdup(f[0]);
}
int th_24(void) { const char *f = nl_langinfo(T_FMT); return th_num("clock24", !strstr(f, "%r") && !strstr(f, "%I")); }
char *th_when(GDateTime *t, int how) { char *s = g_date_time_format(t, how == 2 ? _("%A %-d %B") : how ? _("%a %-d %b") : th_24() ? "%H:%M" : "%-I:%M %p"); return s ? g_strstrip(s) : g_strdup(""); }
char *th_hm(const char *at) { int h, m; if (th_24() || sscanf(at, "%d:%d", &h, &m) != 2) return g_strdup(at); GDateTime *t = g_date_time_new_local(2024, 1, 1, h % 24, m % 60, 0); char *s = th_when(t, 0); g_date_time_unref(t); return s; }
char *th_val(const char *t, const char *n) { gsize l = strlen(n); for (const char *p = t; p && *p; p = strchr(p, '\n'), p = p ? p + 1 : NULL) if (!strncmp(p, n, l) && p[l] == '=') return g_strndup(p + l + 1, strcspn(p + l + 1, "\n")); return NULL; }
struct errand { th_done f; gpointer d; };
static void ran(GObject *o, GAsyncResult *r, gpointer d) { struct errand *e = d; char *out = NULL; int ok = g_subprocess_communicate_utf8_finish(G_SUBPROCESS(o), r, &out, NULL, NULL) && g_subprocess_get_successful(G_SUBPROCESS(o)); if (out) g_strchomp(out); if (e->f) e->f(ok, out ? out : (char *)"", e->d); g_free(out); g_free(e); g_object_unref(o); }
static void go(GPtrArray *v, const char *in, th_done f, gpointer d) {
    g_ptr_array_add(v, NULL); GSubprocess *s = g_subprocess_newv((const char *const *)v->pdata, (in ? G_SUBPROCESS_FLAGS_STDIN_PIPE : 0) | G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL); g_ptr_array_free(v, TRUE);
    if (!s) { if (f) f(0, (char *)"", d); return; } struct errand *e = g_new(struct errand, 1); e->f = f; e->d = d; g_subprocess_communicate_utf8_async(s, in, NULL, ran, e);
}
void th_do(const char *in, th_done f, gpointer d, ...) { GPtrArray *v = g_ptr_array_new(); va_list a; va_start(a, d); for (char *s; (s = va_arg(a, char *));) g_ptr_array_add(v, s); va_end(a); go(v, in, f, d); }
void th_admin(const char *in, th_done f, gpointer d, ...) { GPtrArray *v = g_ptr_array_new(); va_list a; va_start(a, d); g_ptr_array_add(v, "sudo"); g_ptr_array_add(v, "-n"); g_ptr_array_add(v, "/usr/lib/thunder/admin"); for (char *s; (s = va_arg(a, char *));) g_ptr_array_add(v, s); va_end(a); go(v, in, f, d); }

// ---- something slow, with a bar
struct th_job { GSubprocess *p; GtkWidget *bar, *say; void (*f)(int, const char *, gpointer); gpointer d; char *last; int bad; };
static void heard(GObject *s, GAsyncResult *r, gpointer d) {
    struct th_job *j = d; char *t = g_data_input_stream_read_line_finish_utf8(G_DATA_INPUT_STREAM(s), r, NULL, NULL);
    if (!t) { g_object_unref(s); g_subprocess_wait(j->p, NULL, NULL); int ok = !j->bad && g_subprocess_get_if_exited(j->p) && !g_subprocess_get_exit_status(j->p); if (j->bar) g_object_remove_weak_pointer(G_OBJECT(j->bar), (gpointer *)&j->bar); if (j->say) g_object_remove_weak_pointer(G_OBJECT(j->say), (gpointer *)&j->say); g_object_unref(j->p); if (j->f) j->f(ok, ok || j->bad ? j->last ? j->last : "" : _("It stopped before it was done. Try again."), j->d); g_free(j->last); g_free(j); return; }
    char *m = strchr(t, ' '); if (g_str_has_prefix(t, "fail ")) { j->bad = 1; g_free(j->last); j->last = g_strdup(t + 5); }
    else if (g_ascii_isdigit(*t) && m && !j->bad) { if (j->bar) gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(j->bar), CLAMP(atoi(t), 0, 100) / 100.); if (j->say) gtk_label_set_text(GTK_LABEL(j->say), m + 1); g_free(j->last); j->last = g_strdup(m + 1); }
    g_free(t); g_data_input_stream_read_line_async(G_DATA_INPUT_STREAM(s), 0, NULL, heard, j);
}
struct th_job *th_job(const char *const *v, GtkWidget *bar, GtkWidget *say, void (*f)(int, const char *, gpointer), gpointer d) {
    GSubprocess *p = g_subprocess_newv(v, G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDIN_PIPE, NULL); if (!p) return NULL;
    struct th_job *j = g_new0(struct th_job, 1); j->p = p; j->bar = bar; j->say = say; j->f = f; j->d = d; if (bar) g_object_add_weak_pointer(G_OBJECT(bar), (gpointer *)&j->bar); if (say) g_object_add_weak_pointer(G_OBJECT(say), (gpointer *)&j->say);
    g_data_input_stream_read_line_async(g_data_input_stream_new(g_subprocess_get_stdout_pipe(p)), 0, NULL, heard, j); return j;
}
void th_send(struct th_job *j, const char *s) { GOutputStream *o = g_subprocess_get_stdin_pipe(j->p); g_output_stream_write_all(o, s, strlen(s), NULL, NULL, NULL); g_output_stream_flush(o, NULL, NULL); }
void th_stop(struct th_job *j) { th_send(j, "stop\n"); }

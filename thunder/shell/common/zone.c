// Time zones by city.
#include "../th.h"

static GtkWidget *zone; static void (*told)(const char *z, gpointer d); static gpointer arg;
// Type a city, any city that has its own time, and Enter or a click takes it
static void setzone(const char *z) { char *f = g_build_filename("/usr/share/zoneinfo", z, NULL); int ok = *z && !strstr(z, "..") && g_file_test(f, G_FILE_TEST_IS_REGULAR); g_free(f); th_class(zone, "err", !ok); if (ok && told) told(z, arg); }
// Big ones that share their clock with another city, and how some are spelled at home
static const char *const big[][2] = {
    { "America/Los_Angeles", "San Francisco|Seattle|San Diego|San Jose|Las Vegas|Portland|Sacramento" }, { "America/New_York", "Boston|Washington|Miami|Atlanta|Philadelphia|Orlando|Charlotte" }, { "America/Chicago", "Dallas|Houston|Austin|San Antonio|Minneapolis|New Orleans|Nashville" }, { "America/Denver", "Salt Lake City|Albuquerque" }, { "America/Toronto", "Ottawa|Québec|Montréal" }, { "America/Edmonton", "Calgary" },
    { "America/Mexico_City", "Ciudad de México|Guadalajara" }, { "America/Bogota", "Bogotá|Medellín" }, { "America/Sao_Paulo", "São Paulo|Rio de Janeiro|Brasília|Belo Horizonte|Porto Alegre|Curitiba" }, { "Europe/London", "Manchester|Birmingham|Edinburgh|Glasgow|Liverpool" }, { "Europe/Berlin", "München|Munich|Hamburg|Frankfurt|Köln|Cologne|Stuttgart|Leipzig" }, { "Europe/Vienna", "Wien|Graz|Salzburg" }, { "Europe/Zurich", "Zürich|Genève|Geneva|Basel|Bern" },
    { "Europe/Paris", "Lyon|Marseille|Toulouse|Nice|Bordeaux|Lille|Strasbourg" }, { "Europe/Brussels", "Bruxelles|Antwerpen" }, { "Europe/Amsterdam", "Rotterdam|Den Haag|Utrecht" }, { "Europe/Madrid", "Barcelona|Valencia|Sevilla" }, { "Europe/Lisbon", "Lisboa|Porto" }, { "Europe/Rome", "Roma|Milano|Milan|Napoli|Torino" }, { "Europe/Warsaw", "Warszawa|Kraków|Gdańsk|Wrocław|Poznań" }, { "Europe/Prague", "Praha" }, { "Europe/Copenhagen", "København" }, { "Europe/Moscow", "Москва|Санкт-Петербург|Saint Petersburg" }, { "Europe/Kyiv", "Київ|Львів" },
    { "Asia/Tokyo", "東京|大阪|京都|名古屋|札幌|福岡|Osaka|Kyoto" }, { "Asia/Seoul", "서울|부산|인천|대구|Busan" }, { "Asia/Shanghai", "北京|上海|广州|深圳|成都|Beijing|Guangzhou|Shenzhen" }, { "Asia/Hong_Kong", "香港" }, { "Asia/Taipei", "台北" }, { "Asia/Kolkata", "Mumbai|Delhi|Bangalore|Chennai|Hyderabad" }, { "Asia/Ho_Chi_Minh", "Hanoi" }, { "Asia/Jerusalem", "Tel Aviv" }, { "Europe/Istanbul", "Ankara|İstanbul" }, { "Africa/Johannesburg", "Cape Town|Durban" }, { "Pacific/Auckland", "Wellington" } };
static char *plain(const char *z) { char *r = g_strdup(z); g_strdelimit(r, "_", ' '); return r; }
static gboolean chosen(GtkEntryCompletion *c, GtkTreeModel *m, GtkTreeIter *i, gpointer d) { (void)c; (void)d; char *z, *n; gtk_tree_model_get(m, i, 0, &n, 1, &z, -1); gtk_entry_set_text(GTK_ENTRY(zone), n); setzone(z); g_free(z); g_free(n); return TRUE; }
static gboolean fits(GtkEntryCompletion *c, const char *k, GtkTreeIter *i, gpointer d) { (void)d; char *n; gtk_tree_model_get(gtk_entry_completion_get_model(c), i, 0, &n, -1); char *l = n ? g_utf8_casefold(n, -1) : NULL; int r = l && strstr(l, k); g_free(l); g_free(n); return r; }
// "berlin" and Enter is how people type, so the first city that starts like that will do
static void entered(GtkEntry *e, gpointer d) {
    (void)d; GtkTreeModel *m = gtk_entry_completion_get_model(gtk_entry_get_completion(e)); GtkTreeIter i; char *k = g_utf8_casefold(gtk_entry_get_text(e), -1), *z = NULL;
    for (int r = 0; r < 2 && !z && *g_strstrip(k); r++) for (int ok = gtk_tree_model_get_iter_first(m, &i); ok && !z; ok = gtk_tree_model_iter_next(m, &i)) {
        char *n, *id; gtk_tree_model_get(m, &i, 0, &n, 1, &id, -1); char *l = g_utf8_casefold(n, -1), *c = strrchr(l, '/'); if (r ? g_str_has_prefix(l, k) || (c && g_str_has_prefix(c + 1, k)) : !strcmp(l, k) || (c && !strcmp(c + 1, k))) { z = id; id = NULL; gtk_entry_set_text(e, n); } g_free(l); g_free(n); g_free(id);
    }
    setzone(z ? z : ""); g_free(k); g_free(z);
}
static GtkEntryCompletion *zones(void) {
    GtkListStore *s = gtk_list_store_new(2, G_TYPE_STRING, G_TYPE_STRING); char *t = th_file("/usr/share/zoneinfo/tzdata.zi"), *z1 = th_file("/usr/share/zoneinfo/zone1970.tab"), **l = g_strsplit(*z1 ? z1 : t, "\n", 0); GPtrArray *a = g_ptr_array_new_with_free_func(g_free); GHashTable *seen = g_hash_table_new(g_str_hash, g_str_equal);
    for (int i = 0; l[i]; i++) { char **f = g_strsplit(l[i], *z1 ? "\t" : " ", 0); const char *z = NULL; if (*z1) { if (*l[i] != '#' && g_strv_length(f) > 2) z = f[2]; } else if (g_strv_length(f) > 1 && !strcmp(f[0], "Z") && strchr(f[1], '/')) z = f[1]; if (z) g_ptr_array_add(a, g_strdup(z)); g_strfreev(f); } g_strfreev(l);
    // The table only has one city for each clock. The others are links in the other file, and people look for their own capital
    l = g_strsplit(t, "\n", 0); for (int i = 0; l[i]; i++) if (g_str_has_prefix(l[i], "L ")) { char **f = g_strsplit(l[i], " ", 0); if (g_strv_length(f) > 2 && strchr(f[2], '/') && !g_str_has_prefix(f[2], "Etc/") && !g_str_has_prefix(f[2], "US/") && !g_str_has_prefix(f[2], "Canada/") && !g_str_has_prefix(f[2], "Brazil/") && !g_str_has_prefix(f[2], "Mexico/") && !g_str_has_prefix(f[2], "Chile/")) g_ptr_array_add(a, g_strdup(f[2])); g_strfreev(f); } g_strfreev(l);
    for (guint i = 0; i < a->len; i++) { if (!g_hash_table_add(seen, a->pdata[i])) continue; GtkTreeIter it; char *n = plain(a->pdata[i]); gtk_list_store_append(s, &it); gtk_list_store_set(s, &it, 0, n, 1, a->pdata[i], -1); g_free(n); }
    gtk_tree_sortable_set_sort_column_id(GTK_TREE_SORTABLE(s), 0, GTK_SORT_ASCENDING); g_hash_table_destroy(seen); g_ptr_array_unref(a); g_free(t); g_free(z1);
    for (unsigned i = 0; i < G_N_ELEMENTS(big); i++) { char **n = g_strsplit(big[i][1], "|", 0); for (int k = 0; n[k]; k++) { GtkTreeIter it; gtk_list_store_append(s, &it); gtk_list_store_set(s, &it, 0, n[k], 1, big[i][0], -1); } g_strfreev(n); }
    GtkEntryCompletion *c = gtk_entry_completion_new(); gtk_entry_completion_set_model(c, GTK_TREE_MODEL(s)); g_object_unref(s); gtk_entry_completion_set_text_column(c, 0); gtk_entry_completion_set_match_func(c, fits, NULL, NULL); gtk_entry_completion_set_minimum_key_length(c, 2); g_signal_connect(c, "match-selected", G_CALLBACK(chosen), NULL); return c;
}
// Clicked into: the old city is marked, so typing replaces it
static gboolean mark(gpointer e) { gtk_editable_select_region(GTK_EDITABLE(e), 0, -1); g_object_unref(e); return FALSE; }
static gboolean into(GtkWidget *w, GdkEvent *e, gpointer d) { (void)e; (void)d; g_idle_add(mark, g_object_ref(w)); return FALSE; }
GtkWidget *th_zone(const char *now, void (*f)(const char *z, gpointer d), gpointer d) {
    told = f; arg = d; char *n = plain(now); zone = gtk_entry_new(); gtk_entry_set_text(GTK_ENTRY(zone), n); gtk_entry_set_width_chars(GTK_ENTRY(zone), 26); GtkEntryCompletion *c = zones(); gtk_entry_set_completion(GTK_ENTRY(zone), c); g_object_unref(c); g_signal_connect(zone, "activate", G_CALLBACK(entered), NULL); g_signal_connect(zone, "focus-in-event", G_CALLBACK(into), NULL); g_free(n); return zone;
}

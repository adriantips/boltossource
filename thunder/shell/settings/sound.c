// Sound: where it comes out, where it goes in, and how loud.
#include "set.h"

static struct { GtkWidget *vol, *off, *which, *none, *rows; char *ids; } s[2]; static int mute;
static void vol(GtkRange *r, gpointer d) { if (!mute) th_snd_vol(GPOINTER_TO_INT(d), (int)gtk_range_get_value(r)); }
static void hush(int on, gpointer d) { th_snd_mute(GPOINTER_TO_INT(d), !on); }
static void use(const char *id, gpointer d) { th_snd_use(GPOINTER_TO_INT(d), id); }
static void got(GPtrArray *l, gpointer d) {
    int in = GPOINTER_TO_INT(d); GString *k = g_string_new(NULL); struct snd *n = NULL; for (guint i = 0; i < l->len; i++) { struct snd *x = l->pdata[i]; g_string_append_printf(k, "%s\n", x->id); if (x->now) n = x; } if (!n && l->len) n = l->pdata[0];
    if (!s[in].ids || strcmp(s[in].ids, k->str)) { g_free(s[in].ids); s[in].ids = g_strdup(k->str); g_object_set_data(G_OBJECT(s[in].which), "hush", l); gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(s[in].which)); for (guint i = 0; i < l->len; i++) { struct snd *x = l->pdata[i]; gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(s[in].which), x->id, x->name); } }
    if (n) { th_pick(s[in].which, n->id); mute = 1; if (!(gtk_widget_get_state_flags(s[in].vol) & GTK_STATE_FLAG_ACTIVE)) gtk_range_set_value(GTK_RANGE(s[in].vol), n->vol); mute = 0; th_flip(s[in].off, !n->mute); }
    gtk_widget_set_visible(s[in].rows, n != NULL); gtk_widget_set_visible(s[in].none, !n); g_string_free(k, TRUE);
}
static void ask(gpointer d) { (void)d; th_snds(0, got, GINT_TO_POINTER(0)); th_snds(1, got, GINT_TO_POINTER(1)); }
static void beep(GtkWidget *w, gpointer d) { (void)w; (void)d; th_run("python3 -c \"import math,struct,sys;sys.stdout.buffer.write(b''.join(struct.pack('<hh',*[int(9000*math.sin(i*2*math.pi*(523 if i<14400 else 784)/48000)*min(1,(28800-i)/6000))]*2) for i in range(28800)))\" | pacat --rate=48000 --format=s16le --channels=2"); }
void p_sound(GtkWidget *p) {
    static const char *const t[2][4] = { { NULL, N_("Output"), N_("Volume"), N_("There's nothing to play sound with.") }, { N_("Microphone"), N_("Input"), N_("Level"), N_("There's no microphone.") } };
    for (int i = 0; i < 2; i++) {
        GtkWidget *c = th_card(p, t[i][0] ? _(t[i][0]) : NULL), *b = s[i].rows = th_add(c, th_box(1, 14, 0), 0), *h = th_box(0, 14, 0); s[i].none = th_add(c, th_label(_(t[i][3]), "dim"), 0); gtk_widget_set_no_show_all(s[i].none, TRUE);
        s[i].vol = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 100, 1); gtk_scale_set_draw_value(GTK_SCALE(s[i].vol), FALSE); gtk_widget_set_size_request(s[i].vol, 240, -1); g_signal_connect(s[i].vol, "value-changed", G_CALLBACK(vol), GINT_TO_POINTER(i)); s[i].off = th_switch(1, hush, GINT_TO_POINTER(i)); th_add(h, s[i].vol, 0); th_add(h, s[i].off, 0);
        s[i].which = th_combo(NULL, NULL, use, GINT_TO_POINTER(i)); th_row(b, _(t[i][2]), NULL, h); th_row(b, _(t[i][1]), NULL, s[i].which); if (!i) th_row(b, _("Test"), _("Two short notes"), th_button(_("Play"), NULL, beep, NULL));
    }
    th_snd_watch(ask, NULL);
}

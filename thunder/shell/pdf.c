// PDF: reads them. Poppler draws the pages, only the ones you're looking at.
#include "th.h"
#include <cairo-pdf.h>
#include <poppler.h>
#include <math.h>
struct pg { PopplerPage *p; double w, h; GtkWidget *a; cairo_surface_t *s; double z; GList *hit, *links; };
struct spot { int p; double x, y; };
static GtkWidget *win, *box, *sc, *no, *of, *find, *stack, *msg; static PopplerDocument *doc; static struct pg *pg; static int n, at; static double z = 1.25; static GQueue shown = G_QUEUE_INIT; static char *last; static struct pg *hp; static int hi;
static struct spot from, to; static int held, moved_, picked; static PopplerSelectionStyle how;     // what's marked: from here to there, over as many pages as it takes

// The part of the marked text that's on this page
static int part(struct pg *p, PopplerRectangle *r) {
    int i = (int)(p - pg), back = to.p < from.p; struct spot *a = back ? &to : &from, *b = back ? &from : &to; if (!picked || i < a->p || i > b->p) return 0;
    r->x1 = i == a->p ? a->x : 0; r->y1 = i == a->p ? a->y : 0; r->x2 = i == b->p ? b->x : p->w; r->y2 = i == b->p ? b->y : p->h; return 1;
}

static gboolean draw(GtkWidget *w, cairo_t *c, gpointer d) {
    struct pg *p = d; int f = gtk_widget_get_scale_factor(w), pw = (int)(p->w * z), ph = (int)(p->h * z);
    if (!p->s || p->z != z) {
        if (p->s) cairo_surface_destroy(p->s); p->z = z; p->s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, pw * f, ph * f); cairo_surface_set_device_scale(p->s, f, f); cairo_t *k = cairo_create(p->s); cairo_set_source_rgb(k, 1, 1, 1); cairo_paint(k); cairo_scale(k, z, z); poppler_page_render(p->p, k); cairo_destroy(k);
        g_queue_remove(&shown, p); g_queue_push_head(&shown, p); if (shown.length > 8) { struct pg *o = g_queue_pop_tail(&shown); cairo_surface_destroy(o->s); o->s = NULL; }
    }
    cairo_set_source_surface(c, p->s, 0, 0); cairo_paint(c); int i = 0; for (GList *l = p->hit; l; l = l->next, i++) { PopplerRectangle *r = l->data; cairo_set_source_rgba(c, 1, .75, 0, p == hp && i == hi ? .55 : .25); cairo_rectangle(c, r->x1 * z, (p->h - r->y2) * z, (r->x2 - r->x1) * z, (r->y2 - r->y1) * z); cairo_fill(c); }
    PopplerRectangle m; if (part(p, &m)) { cairo_region_t *g = poppler_page_get_selected_region(p->p, z, how, &m); gdk_cairo_region(c, g); cairo_set_source_rgba(c, .2, .45, .95, .3); cairo_fill(c); cairo_region_destroy(g); } return FALSE;
}
static double top(int i) { double y = 12; for (int k = 0; k < i; k++) y += (int)(pg[k].h * z) + 12; return y; }
static void go(int i, double dy) { if (i < 0 || i >= n) return; gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sc)), top(i) - 6 + dy); }
static void moved(GtkAdjustment *a, gpointer d) { (void)d; double y = gtk_adjustment_get_value(a) + gtk_adjustment_get_page_size(a) / 3, t = 12; int i = 0; for (; i < n - 1 && t + (int)(pg[i].h * z) + 12 < y; i++) t += (int)(pg[i].h * z) + 12; at = i; char b[16]; g_snprintf(b, 16, "%d", i + 1); if (!gtk_widget_has_focus(no)) gtk_entry_set_text(GTK_ENTRY(no), b); }
static void middle(void) { GtkAdjustment *a = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(sc)); gtk_adjustment_set_value(a, (gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a)) / 2); }
static gboolean settle(gpointer d) { double *v = d; go((int)v[0], v[1] * z); middle(); g_free(v); return FALSE; }
static void size(double nz) { nz = CLAMP(nz, .3, 5); double y = (gtk_adjustment_get_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sc))) - top(at)) / z, *v = g_new(double, 2); z = nz; for (int i = 0; i < n; i++) gtk_widget_set_size_request(pg[i].a, (int)(pg[i].w * z), (int)(pg[i].h * z)); v[0] = at; v[1] = y; g_idle_add(settle, v); }
static void zoomb(GtkWidget *w, gpointer d) { (void)w; size(d ? z * 1.2 : z / 1.2); }
static void wide(GtkWidget *w, gpointer d) { (void)w; (void)d; if (n) size((gtk_widget_get_allocated_width(sc) - 40) / pg[at].w); }
static void jump(GtkEntry *e, gpointer d) { (void)d; go(atoi(gtk_entry_get_text(e)) - 1, 0); gtk_widget_grab_focus(sc); }
static void clear(void) { for (int i = 0; i < n; i++) if (pg[i].hit) { g_list_free_full(pg[i].hit, (GDestroyNotify)poppler_rectangle_free); pg[i].hit = NULL; gtk_widget_queue_draw(pg[i].a); } hp = NULL; }
static void show(struct pg *p, int k) { hp = p; hi = k; PopplerRectangle *r = g_list_nth_data(p->hit, k); gtk_widget_queue_draw(p->a); go((int)(p - pg), MAX(0, (p->h - r->y2) * z - 80)); }
static void seek(GtkEntry *e, gpointer d) {
    int back = d != NULL; const char *t = gtk_entry_get_text(e); if (!n || !*t) { clear(); return; } if (!last || strcmp(last, t)) { clear(); g_free(last); last = g_strdup(t); }
    if (hp && (back ? hi > 0 : hi + 1 < (int)g_list_length(hp->hit))) { show(hp, back ? hi - 1 : hi + 1); return; } int from = hp ? (int)(hp - pg) : at, s = hp ? 1 : 0;
    for (int k = s; k <= n; k++) { struct pg *p = &pg[((back ? from - k : from + k) % n + n) % n]; if (!p->hit) p->hit = poppler_page_find_text(p->p, t); if (p->hit) { if (hp) gtk_widget_queue_draw(hp->a); show(p, back ? (int)g_list_length(p->hit) - 1 : 0); th_class(find, "err", 0); return; } } th_class(find, "err", 1);
}
static void nexth(GtkWidget *w, gpointer d) { (void)w; seek(GTK_ENTRY(find), d); }
static void again(void) { for (int i = 0; i < n; i++) if (pg[i].s) gtk_widget_queue_draw(pg[i].a); }
static void copy(void) {
    GString *t = g_string_new(NULL); PopplerRectangle m; for (int i = 0; i < n; i++) if (part(&pg[i], &m)) { char *x = poppler_page_get_selected_text(pg[i].p, how, &m); if (x && *x) g_string_append_printf(t, "%s%s", t->len ? "\n" : "", x); g_free(x); }
    if (t->len) gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), t->str, (int)t->len); g_string_free(t, TRUE);
}
static void copym(GtkWidget *w, gpointer d) { (void)w; (void)d; copy(); }
static void all(void) { if (!n) return; from = (struct spot){ 0, 0, 0 }; to = (struct spot){ n - 1, pg[n - 1].w, pg[n - 1].h }; how = POPPLER_SELECTION_GLYPH; picked = 1; again(); }
static PopplerAction *link_(struct pg *p, double x, double y) { if (!p->links) p->links = poppler_page_get_link_mapping(p->p); y = p->h - y; for (GList *i = p->links; i; i = i->next) { PopplerLinkMapping *m = i->data; if (x >= m->area.x1 && x <= m->area.x2 && y >= m->area.y1 && y <= m->area.y2) return m->action; } return NULL; }
static void follow(PopplerAction *a) {
    if (a->type == POPPLER_ACTION_URI && (g_str_has_prefix(a->uri.uri, "http") || g_str_has_prefix(a->uri.uri, "mailto:"))) { if (th_ask(win, _("Open this link?"), a->uri.uri, _("Open")) && !g_app_info_launch_default_for_uri(a->uri.uri, NULL, NULL) && *a->uri.uri == 'm' && th_ask(win, _("There's no mail program here yet"), NULL, _("Show in Apps"))) th_run("thunder-store mail"); }
    else if (a->type == POPPLER_ACTION_GOTO_DEST) { PopplerDest *t = a->goto_dest.dest; if (t->type == POPPLER_DEST_NAMED) { t = poppler_document_find_dest(doc, t->named_dest); if (t) { go(t->page_num - 1, 0); poppler_dest_free(t); } } else go(t->page_num - 1, 0); }
}
// The page that was pressed hears about the mouse wherever it goes, so work out which page it's really over
static struct spot over(struct pg *p, double x, double y) { int i = (int)(p - pg); double Y = top(i) + y, X = x - (int)(p->w * z) / 2.; while (i > 0 && Y < top(i)) i--; while (i < n - 1 && Y >= top(i + 1)) i++; return (struct spot){ i, CLAMP((X + (int)(pg[i].w * z) / 2.) / z, 0, pg[i].w), CLAMP((Y - top(i)) / z, 0, pg[i].h) }; }
static gboolean press(GtkWidget *w, GdkEventButton *e, gpointer d) {
    (void)w; struct pg *p = d; gtk_widget_grab_focus(sc);
    if (e->button == 3 && e->type == GDK_BUTTON_PRESS) { GtkWidget *m = gtk_menu_new(), *i = gtk_menu_item_new_with_label(_("Copy")); gtk_widget_set_sensitive(i, picked); g_signal_connect(i, "activate", G_CALLBACK(copym), NULL); gtk_menu_shell_append(GTK_MENU_SHELL(m), i); gtk_menu_attach_to_widget(GTK_MENU(m), win, NULL); gtk_widget_show_all(m); gtk_menu_popup_at_pointer(GTK_MENU(m), (GdkEvent *)e); return TRUE; }
    if (e->button != 1) return FALSE; struct spot s = over(p, e->x, e->y);
    if (e->type == GDK_BUTTON_PRESS) { if ((e->state & GDK_SHIFT_MASK) && picked) to = s; else { from = to = s; picked = 0; } how = POPPLER_SELECTION_GLYPH; held = 1; moved_ = 0; }
    else { from = to = s; picked = 1; moved_ = 1; how = e->type == GDK_2BUTTON_PRESS ? POPPLER_SELECTION_WORD : POPPLER_SELECTION_LINE; } again(); return TRUE;
}
static gboolean motion(GtkWidget *w, GdkEventMotion *e, gpointer d) {
    struct pg *p = d; static int was = -1; if (!held) { int c = link_(p, e->x / z, e->y / z) != NULL; GdkWindow *g = gtk_widget_get_window(w); if (c != was || !gdk_window_get_cursor(g)) { was = c; for (int i = 0; i < n; i++) { GdkWindow *o = gtk_widget_get_window(pg[i].a); if (!o) continue; GdkCursor *k = gdk_cursor_new_from_name(gtk_widget_get_display(w), c ? "pointer" : "text"); gdk_window_set_cursor(o, k); if (k) g_object_unref(k); } } return FALSE; }
    struct spot s = over(p, e->x, e->y); if (!moved_ && s.p == from.p && fabs(s.x - from.x) + fabs(s.y - from.y) < 3 / z) return TRUE; moved_ = picked = 1; to = s;
    GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sc)); double y = top((int)(p - pg)) + e->y - gtk_adjustment_get_value(a), H = gtk_adjustment_get_page_size(a); if (y < 0) gtk_adjustment_set_value(a, gtk_adjustment_get_value(a) + MAX(y, -40)); else if (y > H) gtk_adjustment_set_value(a, gtk_adjustment_get_value(a) + MIN(y - H, 40)); again(); return TRUE;
}
static gboolean release(GtkWidget *w, GdkEventButton *e, gpointer d) { (void)w; struct pg *p = d; if (e->button != 1 || !held) return FALSE; held = 0; PopplerAction *a = moved_ ? NULL : link_(p, e->x / z, e->y / z); if (a) follow(a); return TRUE; }

// Paper. Pages keep their size, unless the paper is smaller
static GtkPrintSettings *ps;
static void sheet(GtkPrintOperation *o, GtkPrintContext *c, int i, GtkPageSetup *s, gpointer d) { (void)o; (void)c; (void)d; if (i < n) gtk_page_setup_set_orientation(s, pg[i].w > pg[i].h ? GTK_PAGE_ORIENTATION_LANDSCAPE : GTK_PAGE_ORIENTATION_PORTRAIT); }
static void ink(GtkPrintOperation *o, GtkPrintContext *c, int i, gpointer d) { (void)o; (void)d; if (i >= n) return; cairo_t *k = gtk_print_context_get_cairo_context(c); double W = gtk_print_context_get_width(c), H = gtk_print_context_get_height(c), f = MIN(1, MIN(W / pg[i].w, H / pg[i].h)); cairo_translate(k, (W - pg[i].w * f) / 2, (H - pg[i].h * f) / 2); cairo_scale(k, f, f); poppler_page_render_for_printing(pg[i].p, k); }
static void print(GtkWidget *w, gpointer d) {
    (void)w; (void)d; if (!n) return; char *l = access("/etc/thunder/print", F_OK) ? NULL : th_out("lpstat -e 2> /dev/null"); int have = l != NULL, none = !l || !*l; g_free(l);
    if (none) { if (th_ask(win, have ? _("There's no printer yet") : _("Printing isn't installed yet"), NULL, _("Settings"))) th_run("thunder-settings print"); return; }
    GtkPrintOperation *o = gtk_print_operation_new(); GError *e = NULL; if (ps) gtk_print_operation_set_print_settings(o, ps); gtk_print_operation_set_n_pages(o, n); gtk_print_operation_set_current_page(o, at); gtk_print_operation_set_job_name(o, gtk_window_get_title(GTK_WINDOW(win))); gtk_print_operation_set_unit(o, GTK_UNIT_POINTS); gtk_print_operation_set_use_full_page(o, TRUE); gtk_print_operation_set_embed_page_setup(o, TRUE);
    g_signal_connect(o, "request-page-setup", G_CALLBACK(sheet), NULL); g_signal_connect(o, "draw-page", G_CALLBACK(ink), NULL); int r = gtk_print_operation_run(o, GTK_PRINT_OPERATION_ACTION_PRINT_DIALOG, GTK_WINDOW(win), &e);
    if (r == GTK_PRINT_OPERATION_RESULT_APPLY) { if (ps) g_object_unref(ps); ps = g_object_ref(gtk_print_operation_get_print_settings(o)); } else if (r == GTK_PRINT_OPERATION_RESULT_ERROR) th_say(win, _("That didn't work.")); g_clear_error(&e); g_object_unref(o);
}
// Pictures get a sheet of paper each, and then they're as good as any other PDF
static char **pics;
static cairo_status_t more(void *b, const unsigned char *s, unsigned k) { g_byte_array_append(b, s, k); return CAIRO_STATUS_SUCCESS; }
static PopplerDocument *photos(GError **e) {
    GByteArray *b = g_byte_array_new(); GtkPaperSize *a = gtk_paper_size_new(NULL); double W = gtk_paper_size_get_width(a, GTK_UNIT_POINTS), H = gtk_paper_size_get_height(a, GTK_UNIT_POINTS); gtk_paper_size_free(a); cairo_surface_t *s = cairo_pdf_surface_create_for_stream(more, b, W, H); cairo_t *c = cairo_create(s); int k = 0;
    for (char **f = pics; *f && k < 100; f++) {
        GdkPixbuf *q = gdk_pixbuf_new_from_file(*f, k || *e ? NULL : e), *p = q ? gdk_pixbuf_apply_embedded_orientation(q) : NULL; g_clear_object(&q); if (!p) continue; g_clear_error(e); int w = gdk_pixbuf_get_width(p), h = gdk_pixbuf_get_height(p); double x = w > h ? H : W, y = w > h ? W : H, m = MIN(1, 3400. / MAX(w, h)), z1;
        if (m < 1) { q = gdk_pixbuf_scale_simple(p, MAX((int)(w * m), 1), MAX((int)(h * m), 1), GDK_INTERP_BILINEAR); g_object_unref(p); p = q; w = gdk_pixbuf_get_width(p); h = gdk_pixbuf_get_height(p); }
        cairo_pdf_surface_set_size(s, x, y); z1 = MIN(.75 / m, MIN((x - 48) / w, (y - 48) / h)); cairo_save(c); cairo_translate(c, (x - w * z1) / 2, (y - h * z1) / 2); cairo_scale(c, z1, z1); gdk_cairo_set_source_pixbuf(c, p, 0, 0); cairo_paint(c); cairo_restore(c); cairo_show_page(c); g_object_unref(p); k++;
    }
    cairo_destroy(c); cairo_surface_finish(s); cairo_surface_destroy(s); GBytes *g = g_byte_array_free_to_bytes(b); PopplerDocument *d = k ? poppler_document_new_from_bytes(g, NULL, e) : NULL; g_bytes_unref(g); return d;
}
static void load(const char *f) {
    GError *e = NULL; char *u = g_filename_to_uri(f, NULL, &e); int pic = u && gdk_pixbuf_get_file_info(f, NULL, NULL) != NULL; char *one[] = { (char *)f, NULL }, **was = pics; if (pic && !pics) pics = one; PopplerDocument *nd = pic ? photos(&e) : u ? poppler_document_new_from_file(u, NULL, &e) : NULL; if (!was) pics = NULL;
    while (!nd && e && g_error_matches(e, POPPLER_ERROR, POPPLER_ERROR_ENCRYPTED)) { g_clear_error(&e); GtkWidget *v, *q = th_dialog(win, _("This file has a password"), NULL, NULL, _("Cancel"), _("Open"), &v), *p = g_object_ref(th_add(v, gtk_entry_new(), 0)); gtk_entry_set_visibility(GTK_ENTRY(p), FALSE); gtk_entry_set_activates_default(GTK_ENTRY(p), TRUE); gtk_widget_show(p); gtk_widget_grab_focus(p); int r = gtk_dialog_run(GTK_DIALOG(q)); if (r == GTK_RESPONSE_ACCEPT) nd = poppler_document_new_from_file(u, gtk_entry_get_text(GTK_ENTRY(p)), &e); g_object_unref(p); gtk_widget_destroy(q); if (r != GTK_RESPONSE_ACCEPT) { g_free(u); return; } }
    g_free(u); if (!nd) { gtk_label_set_text(GTK_LABEL(msg), _("That file won't open")); g_clear_error(&e); gtk_stack_set_visible_child_name(GTK_STACK(stack), "none"); return; }
    clear(); th_empty(box); g_queue_clear(&shown); for (int i = 0; i < n; i++) { if (pg[i].s) cairo_surface_destroy(pg[i].s); if (pg[i].links) poppler_page_free_link_mapping(pg[i].links); g_object_unref(pg[i].p); } picked = held = 0; g_free(pg); if (doc) g_object_unref(doc); doc = nd; n = poppler_document_get_n_pages(doc); pg = g_new0(struct pg, MAX(n, 1)); at = 0;
    int k = 0, W = gtk_widget_get_allocated_width(sc); double most = 1; for (int i = 0; i < n; i++) if ((pg[k].p = poppler_document_get_page(doc, i))) { poppler_page_get_size(pg[k].p, &pg[k].w, &pg[k].h); most = MAX(most, pg[k].w); k++; }
    n = k; z = CLAMP(((W > 200 ? W : 860) - 40) / most, .3, 1.25); for (int i = 0; i < n; i++) { struct pg *p = &pg[i]; p->a = gtk_drawing_area_new(); gtk_widget_set_halign(p->a, GTK_ALIGN_CENTER); gtk_widget_set_size_request(p->a, (int)(p->w * z), (int)(p->h * z)); gtk_widget_add_events(p->a, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK); g_signal_connect(p->a, "draw", G_CALLBACK(draw), p); g_signal_connect(p->a, "button-press-event", G_CALLBACK(press), p); g_signal_connect(p->a, "motion-notify-event", G_CALLBACK(motion), p); g_signal_connect(p->a, "button-release-event", G_CALLBACK(release), p); th_add(box, p->a, 0); }
    char *b = g_path_get_basename(f), *t = pic ? g_strdup(b) : g_strdup_printf("%s - PDF", b), o[24]; gtk_window_set_title(GTK_WINDOW(win), t); g_free(b); g_free(t); g_snprintf(o, 24, _("of %d"), n); gtk_label_set_text(GTK_LABEL(of), o); gtk_entry_set_text(GTK_ENTRY(no), "1"); gtk_widget_show_all(box); gtk_stack_set_visible_child_name(GTK_STACK(stack), "doc"); go(0, 0); gtk_widget_grab_focus(sc);
}
static void open_(GtkWidget *w, gpointer d) { (void)w; (void)d; GtkWidget *c = gtk_file_chooser_dialog_new(_("Open a PDF"), GTK_WINDOW(win), GTK_FILE_CHOOSER_ACTION_OPEN, _("Cancel"), GTK_RESPONSE_CANCEL, _("Open"), GTK_RESPONSE_ACCEPT, NULL); th_class(c, "th", 1); GtkFileFilter *f = gtk_file_filter_new(); gtk_file_filter_add_mime_type(f, "application/pdf"); gtk_file_filter_add_pattern(f, "*.pdf"); gtk_file_chooser_set_filter(GTK_FILE_CHOOSER(c), f); char *s = gtk_dialog_run(GTK_DIALOG(c)) == GTK_RESPONSE_ACCEPT ? gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(c)) : NULL; gtk_widget_destroy(c); if (s) load(s); g_free(s); }
static gboolean keys(GtkWidget *w, GdkEventKey *e, gpointer d) {
    (void)d; int k = (int)gdk_keyval_to_lower(e->keyval), c = (e->state & GDK_CONTROL_MASK) != 0, typing = GTK_IS_ENTRY(gtk_window_get_focus(GTK_WINDOW(w))); GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sc)); double pgsz = gtk_adjustment_get_page_size(a) * .9;
    if (c && k == 'f') gtk_widget_grab_focus(find); else if (c && k == 'o') open_(NULL, NULL); else if (c && k == 'p') print(NULL, NULL); else if (c && (k == '+' || k == '=' || k == GDK_KEY_KP_Add)) size(z * 1.2); else if (c && (k == '-' || k == GDK_KEY_KP_Subtract)) size(z / 1.2); else if (typing) return FALSE; else if (c && k == 'c') copy(); else if (c && k == 'a') all(); else if (k == GDK_KEY_space || k == GDK_KEY_Page_Down) gtk_adjustment_set_value(a, gtk_adjustment_get_value(a) + pgsz); else if (k == GDK_KEY_Page_Up || k == GDK_KEY_BackSpace) gtk_adjustment_set_value(a, gtk_adjustment_get_value(a) - pgsz); else if (k == GDK_KEY_Home) go(0, 0); else if (k == GDK_KEY_End) gtk_adjustment_set_value(a, gtk_adjustment_get_upper(a)); else if (k == GDK_KEY_Down) gtk_adjustment_set_value(a, gtk_adjustment_get_value(a) + 60); else if (k == GDK_KEY_Up) gtk_adjustment_set_value(a, gtk_adjustment_get_value(a) - 60); else if (k == GDK_KEY_Right) go(at + 1, 0); else if (k == GDK_KEY_Left) go(at - 1, 0); else return FALSE; return TRUE;
}
static gboolean wheel(GtkWidget *w, GdkEventScroll *e, gpointer d) { (void)w; (void)d; if (!(e->state & GDK_CONTROL_MASK)) return FALSE; double dx = 0, dy = 0; int up = e->direction == GDK_SCROLL_UP || (gdk_event_get_scroll_deltas((GdkEvent *)e, &dx, &dy) && dy < 0); size(up ? z * 1.1 : z / 1.1); return TRUE; }

static gboolean soon(gpointer d) { (void)d; print(NULL, NULL); return FALSE; }
static char *path(const char *a) { return g_str_has_prefix(a, "file:") ? g_filename_from_uri(a, NULL, NULL) : g_canonicalize_filename(a, NULL); }

// thunder-pdf [--print] FILE, or a handful of pictures
int main(int argc, char **argv) {
    gtk_init(&argc, &argv); int paper = argc > 2 && !strcmp(argv[1], "--print"); if (paper) { argv++; argc--; } th_style(); g_set_prgname("thunder-pdf"); win = gtk_window_new(GTK_WINDOW_TOPLEVEL); gtk_window_set_title(GTK_WINDOW(win), "PDF"); th_class(win, "th", 1); gtk_window_set_default_size(GTK_WINDOW(win), 860, 720); gtk_window_set_icon_name(GTK_WINDOW(win), "evince");
    GtkWidget *v = th_box(1, 0, 0), *t = th_box(0, 6, 0), *e = th_box(1, 12, 0), *l; gtk_container_add(GTK_CONTAINER(win), v); th_class(t, "tools", 1); th_add(v, t, 0); th_add(t, th_button(_("Open"), "flat", open_, NULL), 0); no = gtk_entry_new(); gtk_entry_set_width_chars(GTK_ENTRY(no), 4); gtk_entry_set_alignment(GTK_ENTRY(no), 1); th_add(t, no, 0); of = th_add(t, th_label("", "dim"), 0); th_add(t, th_tool("zoom-out-symbolic", _("Smaller"), zoomb, NULL), 0); th_add(t, th_tool("zoom-in-symbolic", _("Bigger"), zoomb, "in"), 0); th_add(t, th_button(_("Fit width"), "flat", wide, NULL), 0); th_add(t, th_tool("document-print-symbolic", _("Print"), print, NULL), 0);
    gtk_box_pack_end(GTK_BOX(t), th_tool("go-down-symbolic", _("Next one"), nexth, NULL), 0, 0, 0); gtk_box_pack_end(GTK_BOX(t), th_tool("go-up-symbolic", _("The one before"), nexth, "back"), 0, 0, 0); find = gtk_search_entry_new(); gtk_entry_set_placeholder_text(GTK_ENTRY(find), _("Find in the text")); gtk_box_pack_end(GTK_BOX(t), find, 0, 0, 0);
    stack = gtk_stack_new(); th_add(v, stack, 1); sc = gtk_scrolled_window_new(NULL, NULL); gtk_widget_set_can_focus(sc, TRUE); box = th_box(1, 12, 12); gtk_container_add(GTK_CONTAINER(sc), box); gtk_stack_add_named(GTK_STACK(stack), sc, "doc"); gtk_widget_set_valign(e, GTK_ALIGN_CENTER); gtk_widget_set_halign(e, GTK_ALIGN_CENTER); msg = th_add(e, th_label(_("No file open"), "dim"), 0); th_add(e, l = th_button(_("Open a PDF"), "main", open_, NULL), 0); gtk_widget_set_halign(l, GTK_ALIGN_CENTER); gtk_stack_add_named(GTK_STACK(stack), e, "none");
    g_signal_connect(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sc)), "value-changed", G_CALLBACK(moved), NULL); g_signal_connect(no, "activate", G_CALLBACK(jump), NULL); g_signal_connect(find, "activate", G_CALLBACK(seek), NULL); g_signal_connect(win, "key-press-event", G_CALLBACK(keys), NULL); g_signal_connect(sc, "scroll-event", G_CALLBACK(wheel), NULL); g_signal_connect(win, "destroy", G_CALLBACK(gtk_main_quit), NULL);
    gtk_widget_show_all(win); gtk_stack_set_visible_child_name(GTK_STACK(stack), "none");
    GPtrArray *a = g_ptr_array_new(); char *f = NULL; const char *go[] = { "thunder-pdf", paper ? "--print" : NULL, NULL, NULL };      // pictures share a window, every PDF gets its own
    for (int i = 1; i < argc; i++) { char *x = path(argv[i]); if (x && argc > 2 && gdk_pixbuf_get_file_info(x, NULL, NULL)) g_ptr_array_add(a, x); else if (!f) f = x; else { go[paper ? 2 : 1] = x; g_spawn_async(NULL, (char **)go, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL); g_free(x); } }
    if (a->len) { if (f) { go[paper ? 2 : 1] = f; g_spawn_async(NULL, (char **)go, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL); g_free(f); } f = g_strdup(a->pdata[0]); g_ptr_array_add(a, NULL); pics = (char **)a->pdata; }
    if (f) load(f); g_free(f); pics = NULL; if (n && paper) g_timeout_add(400, soon, NULL); gtk_main(); return 0;
}

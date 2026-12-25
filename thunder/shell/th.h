// Bits the ThunderOS programs share.
#pragma once
#include <gtk/gtk.h>
#include <gio/gdesktopappinfo.h>
#include <glib/gstdio.h>
#include <libintl.h>
#include <sys/stat.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>

#define _(s) gettext(s)
#define N_(s) s

void  th_style(void);                                   // the stylesheet every ThunderOS window uses
char *th_get(const char *key, const char *def);         // ~/.config/thunder/settings; g_free the result
int   th_num(const char *key, int def);
void  th_set(const char *key, const char *val);
int   th_24(void);                                       // 17:05 or 5:05 PM? What Settings says, or else what the language is used to
char *th_when(GDateTime *t, int how);                    // 0 the time, 1 "Wed 23 Dec", 2 "Wednesday 23 December"; g_free the result
char *th_hm(const char *at);                             // "17:05" the way they like it; g_free the result
void  th_only(const char *name, const char *page, void (*show)(const char *page));    // one window each: a second start just brings up the first
void  th_run(const char *cmd);                          // sh -c, and don't wait
char *th_out(const char *cmd);                          // sh -c, first line of what it prints
GtkWidget *th_label(const char *s, const char *cls);
GtkWidget *th_button(const char *s, const char *cls, void (*fn)(GtkWidget *, gpointer), gpointer d);
GtkWidget *th_icon(const char *name, int px);
GtkWidget *th_mark(int px, const char *color);          // the bolt
int   th_live(void);                                    // running from the stick?
int   th_usb(void);                                     // the edition that lives on one, and keeps things
int   th_bare(void);                                    // no password on this account?
int   th_boss(void);                                    // may this person change the system?
void  th_apply(void);                                   // push dark/light, accent and fonts to everything
void  th_rc(void);                                      // keys, mouse and title size, in labwc's own words
// For the small everyday programs
GtkWidget *th_window(const char *name, const char *title, const char *icon, int w, int h);      // styled, one of a kind, and quits when closed
GtkWidget *th_box(int tall, int gap, int margin);
GtkWidget *th_add(GtkWidget *box, GtkWidget *w, int grow);       // pack it and give it back
GtkWidget *th_end(GtkWidget *box, GtkWidget *w);                 // the same from the other side
GtkWidget *th_scroll(GtkWidget *w);
GtkWidget *th_tool(const char *icon, const char *tip, void (*fn)(GtkWidget *, gpointer), gpointer d);
void  th_class(GtkWidget *w, const char *cls, int on);
char *th_data(const char *file);                        // ~/.local/share/thunder/file
char *th_docs(const char *file);                        // the same in Documents
const char *th_dot(void);                               // the decimal mark, "." or ","
int th_digits(const char **s, double *v);                // reads a number the way people write them, and moves past it
int   th_ask(GtkWidget *win, const char *q, const char *sub, const char *yes);
void  th_say(GtkWidget *win, const char *what);
GtkWidget *th_dialog(GtkWidget *win, const char *q, const char *sub, const char *other, const char *no, const char *yes, GtkWidget **in);    // when that's not enough: in is where more can go
int   th_wait(GtkWidget *dialog);                        // 1 yes, 0 no, 2 the other one. And then it's gone
void  th_empty(GtkWidget *box);
void  th_child(gpointer d);                              // for g_spawn: goes when we go
// Pages made of cards made of rows
GtkWidget *th_wrap(const char *s, const char *cls, int chars);   // a label that folds
GtkWidget *th_card(GtkWidget *page, const char *title);
GtkWidget *th_row(GtkWidget *card, const char *name, const char *sub, GtkWidget *w);
GtkWidget *th_switch(int on, void (*fn)(int on, gpointer d), gpointer d);
GtkWidget *th_drop(void); char *th_login(const char *name); int th_taken(const char *u);
GtkWidget *th_combo(const char *const *opts, const char *now, void (*fn)(const char *id, gpointer d), gpointer d);   // id, name, id, name.. NULL
void  th_flip(GtkWidget *sw, int on);                    // move a switch without it telling anybody
void  th_pick(GtkWidget *combo, const char *id);
// What the kernel says, and what only root may do
char *th_file(const char *path);                         // all of it, or ""
char *th_kern(const char *name);                         // /sys/kernel/thunder/name, or NULL if this kernel hasn't got it
char *th_stick(char **f, char **sub);                  // a line of /sys/kernel/thunder/eject, split at |. What people call it, and under that what it is
char *th_val(const char *text, const char *name);        // from "name=value" lines, or NULL
typedef void (*th_done)(int ok, char *out, gpointer d);
void  th_do(const char *in, th_done f, gpointer d, ...);     // any command, NULL at the end. in goes to its stdin
void  th_admin(const char *in, th_done f, gpointer d, ...);  // the same for /usr/lib/thunder/admin
// Something slow that prints "percent message", and "fail why" if it went wrong
struct th_job;
struct th_job *th_job(const char *const *argv, GtkWidget *bar, GtkWidget *say, void (*f)(int ok, const char *last, gpointer d), gpointer d);
void  th_stop(struct th_job *j), th_send(struct th_job *j, const char *text);
// Languages we speak, and every keyboard we know. id, name.. NULL
extern const char *const th_langs[], *const th_keys[];
const char *const *th_abc(const char *const *pairs);
const char *th_lang(void);                               // de_DE, or en_US when nobody said
const char *th_keyof(const char *lang);                  // the keyboard people there have
void  th_setlang(const char *id), th_setkeys(const char *id), th_env(void);
void  th_kbd(char **a, char **b), th_setkeys2(const char *id), th_swapkeys(void);     // the second keyboard is "" for most people
const char *th_keyname(const char *id);
// common/wifi.c: a switch, a list, a password. Fits in Settings, the panel and the first start
int   th_wifi_there(void);                               // is there a card we can drive?
void th_wifi_card(void (*f)(const char *name, gpointer d), gpointer d);  // calls f if there's one we can't use
void th_cable_card(void (*f)(const char *, gpointer), gpointer d);        // and for the kind with a cable
int   th_wifi_now(char **name);                          // 0 off or none, 1 looking, 2 joining, 3 to 6 connected, by how well
GtkWidget *th_wifi(int rows);                            // rows is how tall the list may get
GtkWidget *th_bars(void); void th_bars_set(GtkWidget *w, int n);     // the little fan: 0 to 3 lit, -1 crossed out
GtkWidget *th_zone(const char *now, void (*f)(const char *zone, gpointer d), gpointer d);     // a field that knows cities
GtkWidget *th_looks(GtkWidget *page, GtkWidget *win, void (*changed)(void), int thumb);     // dark or light, a colour, a wallpaper. Gives back its first card
// common/snd.c: what plays and what listens
struct snd { char *id, *name; int vol, mute, now; };
void  th_snds(int in, void (*f)(GPtrArray *l, gpointer d), gpointer d);      // asks, then calls f. The list is only lent
void  th_snd_vol(int in, int v), th_snd_mute(int in, int on), th_snd_use(int in, const char *id);
GObject *th_way(GAppInfo *a);                          // a launch context for that app. Games go to the graphics card, if there's one awake
void  th_snd_watch(void (*f)(gpointer d), gpointer d);   // f whenever something about it changed

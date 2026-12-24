// What the parts of the desktop know about each other
#pragma once
#include <gdk/gdkwayland.h>
#include <gtk-layer-shell/gtk-layer-shell.h>
#include "../th.h"

// pop.c: windows that stick to the edges, and popups. A second click on the same button closes them
GtkWidget *layer(int lay, int excl, int l, int r, int t, int b);
void       seethrough(GtkWidget *w);
enum { MENU = 1, SOUND, CLOCK, NET, STICKS, ASK };
GtkWidget *mkpop(int id, int right);        // the box to fill, or NULL if this only closed it
void       unpop(void), popshow(void), onmain(void);
int        popped(int id);
void       hint(GtkWidget *w, const char *s);        // a tooltip that keeps quiet while something is open
GtkWidget *line(const char *icon, const char *text, const char *more, void (*fn)(GtkWidget *, gpointer), gpointer d);     // a row to click
void       run1(GtkWidget *w, gpointer cmd);                                  // close the popup and run something
// wall.c
void mkwall(void), wallagain(void), dark(int on);
void screens(void); GdkMonitor *mainscreen(void);        // look again which screens there are, and which one has the panel
// menu.c
void launcher(GtkWidget *w, gpointer d), launch(GAppInfo *a);
void pinmenu(const char *id, GtkWidget *at, GdkEvent *e, void (*close)(gpointer), gpointer d);
// tasks.c
GtkWidget *mktasks(void); void pins(void); void tops(struct wl_registry *r, uint32_t n, uint32_t v), focus(const char *app);
int  closeall(void); char *stillopen(void); void aside(void);                                   // how many windows are left, and their names
// tray.c
GtkWidget *mktray(void); void trayagain(void), volkey(const char *how), otherkeys(void);
// guests.c: programs that are running without a window
GtkWidget *mkguests(void);
// note.c
void mknotes(void), notesagain(void), notelist(GtkWidget *box);
void notify(const char *title, const char *text, const char *icon, const char *run);
int  unread(void); void setquiet(int on);
void marked(void);                                                            // tray.c: the dot next to the clock
// still.c: nobody's touching anything
void idles(struct wl_registry *r, uint32_t n, uint32_t v), stillagain(void);
extern struct wl_seat *seat;
// clip.c: what you copied stays, even when its program goes
void clips(struct wl_registry *r, uint32_t n);
// due.c
void due(GDateTime *t);
// bye.c
void bye(const char *what);

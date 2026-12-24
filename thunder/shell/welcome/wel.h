// The first start and the installer: one window, one question at a time.
#pragma once
#include "../th.h"

enum { LANG, KEYS, AIR, PICK, WHERE, WHO, SURE, WORK, DONE, YOU, LOOK, MORE, GET, FIN, PAGES };
struct page { const char *title, *sub, *next; void (*make)(GtkWidget *p); int (*leave)(void); };      // leave says 0 when something's still missing
extern GtkWidget *win, *next, *back;
extern int live;
void go(int step);                          // 1 on, -1 back, 0 the same page again
void jump(int page);
void forget(int page);                      // answered for good
void ready(int ok);                         // may they press Next?
void bye(void);
GtkWidget *heading(const char *title, const char *sub);
GtkWidget *rows(GtkWidget *p, void (*f)(GtkListBox *, GtkListBoxRow *, gpointer), int grow);
void ring(const char *title, const char *text);     // a notification
void m_lang(GtkWidget *p), m_keys(GtkWidget *p), m_air(GtkWidget *p), m_look(GtkWidget *p), m_more(GtkWidget *p), m_get(GtkWidget *p), m_fin(GtkWidget *p);
void m_pick(GtkWidget *p), m_where(GtkWidget *p), m_who(GtkWidget *p), m_you(GtkWidget *p), m_sure(GtkWidget *p), m_work(GtkWidget *p), m_done(GtkWidget *p);
int l_more(void), l_who(void), l_you(void);
int wired(void), busy(void), wants(void);           // is there a cable? is something running? is anything ticked?

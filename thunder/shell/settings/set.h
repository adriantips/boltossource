// What the pages of Settings share
#pragma once
#include "../th.h"
#define ONCE static int once; if (once++) return
extern GtkWidget *win;
void turn(const char *id);
GtkWidget *info(GtkWidget *card, const char *name, const char *cmd);    // name, and what the command says, once it has said it
void askagain(GtkWidget *l);                                            // have it say it again
GtkWidget *only(GtkWidget *page, GtkWidget *w);                          // grey, unless you may change the system
void refresh(void);                                                 // everybody look at the new settings
// One function a page. They run the first time somebody opens it. The second one says if this computer has any use for it
void p_net(GtkWidget *p), p_look(GtkWidget *p), p_display(GtkWidget *p), p_sound(GtkWidget *p), p_notify(GtkWidget *p), p_input(GtkWidget *p), p_power(GtkWidget *p), p_storage(GtkWidget *p), p_updates(GtkWidget *p), p_apps(GtkWidget *p), p_time(GtkWidget *p), p_user(GtkWidget *p), p_print(GtkWidget *p), p_access(GtkWidget *p), p_opsec(GtkWidget *p), p_about(GtkWidget *p);
void vpncard(GtkWidget *p);

// Appearance.
#include "set.h"

static void stats(int on, gpointer d) { (void)d; th_set("stats", on ? "1" : "0"); th_run("thunder-shell reload"); }
void p_look(GtkWidget *p) { GtkWidget *c = th_looks(p, win, refresh, 168); th_row(c, _("Processor and memory on the panel"), _("Two small numbers next to the clock"), th_switch(th_num("stats", 0), stats, NULL)); }

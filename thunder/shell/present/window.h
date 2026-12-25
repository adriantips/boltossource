#pragma once
// Where a finished picture goes: a Wayland surface, or an X11 window by its number.
#include <stdint.h>
struct wl_display; struct wl_surface; struct window;
struct place { struct wl_display *dpy; struct wl_surface *sf; uint32_t win; char name[64]; };
int place_size(struct place *p, uint32_t *w, uint32_t *h);                                       // X11 only, a Wayland window is as big as its picture
struct window *window_new(struct place *p, uint32_t w, uint32_t h, int kind, int alpha);       // kind: 0 BGRA, 1 RGBA, 2 and 3 the same with 10 bits a color
 void window_drop(struct window *w);
int window_show(struct window *w, const void *px, int wait);                                     // 1 it changed its size, -1 it's gone. wait: one picture per refresh

#pragma once
#include "k.h"
// What drm.c wants from a graphics card. All of it is optional: with no driver at all there's still the framebuffer the firmware left us.
struct gfb { int res; u32 wpx, h, np; u8 **pg; };                 // a buffer the card may read by itself, wpx pixels a line
extern char g_gpuname[64];
struct gpu {
    const char *name; u32 maxw, maxh;
    int  (*mode)(u32 w, u32 h);                                   // sets g_fb and friends
    int  (*want)(u32 *w, u32 *h);                                 // the size the screen would like best, if it says
    void (*show)(int x, int y, int w, int h);                     // g_fb changed here
    int  (*direct)(struct gfb *f, u32 w, u32 h, i32 (*r)[4], int n); void (*forget)(struct gfb *f);      // put it on screen without us copying
    int  (*cursor)(const u32 *px, int on); void (*at)(int x, int y);      // 64 by 64, premultiplied
    int  (*many)(void);                                           // how many screens it can drive, if it can do more than one. Everything above then means screen g_head
    void (*turn)(void);                                           // end of a frame
    int  (*modes)(u32 (*wh)[2], int most);                        // the sizes this screen really has. Without it everything usual is offered
};
struct pic { u8 **fb; u32 *w, *h, *p; int *swap; }; extern struct pic g_pic[4]; extern int g_head;      // where each screen's picture is
extern struct gpu *g_gpu; void gpu_init(void), gpu_text(void);

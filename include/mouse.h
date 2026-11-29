#pragma once
#include <stdint.h>

#define MOUSE_LEFT   0x01
#define MOUSE_RIGHT  0x02
#define MOUSE_MIDDLE 0x04

int     mouse_init(int screen_w, int screen_h);
int     mouse_ps2_present(void);
void    mouse_set_bounds(int screen_w, int screen_h);
int     mouse_x(void);
int     mouse_y(void);
uint8_t mouse_buttons(void);
uint8_t mouse_take_pressed(void);
void    mouse_inject(int dx, int dy, uint8_t buttons, int wheel);
int     mouse_poll_event(void);
void    mouse_take_delta(int *dx, int *dy);
void    mouse_warp(int x, int y);
int     mouse_wheel(void);

#pragma once
void console_init(void);
void console_clear(void);
void console_cursor_tick(void);
void console_set_sink(void (*fn)(char));
void (*console_get_sink(void))(char);
void console_detach(void);

#define BOOT_BG    0x000000
#define BOOT_GHOST 30
void console_boot_mark(int W, int H, int *x, int *y, int *size);
void console_reveal(void);

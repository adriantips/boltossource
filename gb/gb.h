#pragma once
#include <stdint.h>

#define GB_W 160
#define GB_H 144

#define GB_HZ       4194304
#define GB_LINE_T   456
#define GB_FRAME_T  (GB_LINE_T * 154)

enum {
    GB_RIGHT = 0x01, GB_LEFT = 0x02, GB_UP = 0x04, GB_DOWN = 0x08,
    GB_A = 0x10, GB_B = 0x20, GB_SELECT = 0x40, GB_START = 0x80
};

enum { MBC_NONE = 0, MBC1, MBC2, MBC3, MBC5 };

typedef struct {
    uint8_t  a, f, b, c, d, e, h, l;
    uint16_t sp, pc;
    int      ime, ime_pending, halted, stopped;
    int64_t  cyc;

    uint8_t *rom;
    uint32_t rom_len;
    int      rom_banks;
    uint8_t *xram;
    uint32_t xram_len;
    int      xram_banks;
    uint8_t  vram[0x2000];
    uint8_t  wram[0x2000];
    uint8_t  oam[0xA0];
    uint8_t  hram[0x7F];
    uint8_t  io[0x80];
    uint8_t  ie;

    int      mbc, has_battery, xram_on, xram_dirty;
    int      rom_bank, ram_bank, mbc1_mode;

    int      line_t;
    uint8_t  fb[GB_W * GB_H];
    int      frame_ready;
    int      win_line;

    int      div_t, tima_t;

    uint8_t  buttons;

    struct {
        int      on;
        int      seq, seq_t;
        struct {
            int on, dac, freq, timer, duty, dpos;
            int len, len_on;
            int vol, env_dir, env_per, env_t;
            int swp_per, swp_dir, swp_sh, swp_t, swp_on, swp_shadow;
        } ch1, ch2;
        struct { int on, dac, freq, timer, pos, len, len_on, level; uint8_t ram[16]; } ch3;
        struct { int on, dac, timer, div, sh, width, lfsr, len, len_on,
                     vol, env_dir, env_per, env_t; } ch4;
        int      samp_t;
    } apu;

    char     title[17];
    const char *err;
} gb_t;

int  gb_load(gb_t *gb, uint8_t *rom, uint32_t len);
void gb_reset(gb_t *gb);
void gb_free(gb_t *gb);

void gb_run_frame(gb_t *gb, int max_t);

uint8_t gb_rd(gb_t *gb, uint16_t addr);
void    gb_wr(gb_t *gb, uint16_t addr, uint8_t v);
int     gb_step(gb_t *gb);
void    gb_ppu_step(gb_t *gb, int t);
void    gb_timer_step(gb_t *gb, int t);
void    gb_apu_step(gb_t *gb, int t);
void    gb_apu_write(gb_t *gb, uint16_t addr, uint8_t v);
uint8_t gb_apu_read(gb_t *gb, uint16_t addr);
void    gb_irq(gb_t *gb, int bit);

#define GB_AUDIO_RING 8192
extern int16_t gb_audio[GB_AUDIO_RING * 2];
extern volatile int gb_audio_w, gb_audio_r;

#define R_P1   0x00
#define R_DIV  0x04
#define R_TIMA 0x05
#define R_TMA  0x06
#define R_TAC  0x07
#define R_IF   0x0F
#define R_LCDC 0x40
#define R_STAT 0x41
#define R_SCY  0x42
#define R_SCX  0x43
#define R_LY   0x44
#define R_LYC  0x45
#define R_DMA  0x46
#define R_BGP  0x47
#define R_OBP0 0x48
#define R_OBP1 0x49
#define R_WY   0x4A
#define R_WX   0x4B

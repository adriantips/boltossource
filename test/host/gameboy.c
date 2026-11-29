#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "../../gb/gb.h"
#include "../../gb/gb_cpu.c"
#include "../../gb/gb_mem.c"
#include "../../gb/gb_ppu.c"
#include "../../gb/gb_apu.c"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); \
                                       printf("\n"); fails++; } } while (0)

static uint8_t rom[0x20000];
static gb_t g;

static void boot(const uint8_t *code, int n, uint8_t carttype, uint32_t len) {
    memset(rom, 0, sizeof(rom));
    rom[0x147] = carttype;
    rom[0x148] = 0x01;
    rom[0x149] = 0x02;
    memcpy(rom + 0x134, "TESTCART", 8);
    uint8_t sum = 0;
    for (int i = 0x134; i <= 0x14C; i++) sum = (uint8_t)(sum - rom[i] - 1);
    rom[0x14D] = sum;
    if (code) memcpy(rom + 0x150, code, (size_t)n);

    int rc = gb_load(&g, rom, len);
    if (rc != 0) { printf("FAIL: gb_load refused the test cartridge: %s\n", g.err); fails++; }
    g.pc = 0x150;
    static uint8_t xram[8192];
    memset(xram, 0, sizeof(xram));
    g.xram = xram;
    g.xram_len = sizeof(xram);
}

static void run(int instrs) { for (int i = 0; i < instrs; i++) gb_step(&g); }

#define FZ_ 0x80
#define FN_ 0x40
#define FH_ 0x20
#define FC_ 0x10

static void daa_oracle(uint8_t *a, uint8_t *f) {
    int v = *a, n = (*f & FN_) != 0, h = (*f & FH_) != 0, c = (*f & FC_) != 0;
    if (!n) {
        if (c || v > 0x99) { v += 0x60; c = 1; }
        if (h || (v & 0x0F) > 0x09) v += 0x06;
    } else {
        if (c) v -= 0x60;
        if (h) v -= 0x06;
    }
    *a = (uint8_t)v;
    *f = (uint8_t)((*a == 0 ? FZ_ : 0) | (n ? FN_ : 0) | (c ? FC_ : 0));
}

static void daa_matches(void) {
    static const uint8_t code[] = { 0x27 };
    int bad = 0, first_a = -1, first_f = 0;

    for (int a = 0; a < 256; a++) {
        for (int fl = 0; fl < 16; fl++) {
            uint8_t f = (uint8_t)(((fl & 1) ? FZ_ : 0) | ((fl & 2) ? FN_ : 0) |
                                  ((fl & 4) ? FH_ : 0) | ((fl & 8) ? FC_ : 0));
            boot(code, sizeof(code), 0x00, 0x8000);
            g.a = (uint8_t)a;
            g.f = f;
            gb_step(&g);

            uint8_t wa = (uint8_t)a, wf = f;
            daa_oracle(&wa, &wf);
            if (g.a != wa || (g.f & 0xF0) != wf) {
                if (!bad) { first_a = a; first_f = f; }
                bad++;
            }
        }
    }
    CHECK(bad == 0, "DAA disagrees with the spec in %d of 4096 cases "
                    "(first: A=%02X F=%02X)", bad, first_a, first_f);
}

static void flags_are_right(void) {
    { static const uint8_t c[] = { 0x3E, 0x0F, 0xC6, 0x01 };
      boot(c, sizeof(c), 0, 0x8000); run(2);
      CHECK(g.a == 0x10, "ADD: A is %02X, expected 10", g.a);
      CHECK((g.f & FH_) && !(g.f & FC_) && !(g.f & FZ_) && !(g.f & FN_),
            "ADD 0F+01: flags %02X, expected H only", g.f); }

    { static const uint8_t c[] = { 0x3E, 0xFF, 0xC6, 0x01 };
      boot(c, sizeof(c), 0, 0x8000); run(2);
      CHECK(g.a == 0x00, "ADD wrap: A is %02X", g.a);
      CHECK((g.f & (FZ_ | FH_ | FC_)) == (FZ_ | FH_ | FC_) && !(g.f & FN_),
            "ADD FF+01: flags %02X, expected Z H C", g.f); }

    { static const uint8_t c[] = { 0x3E, 0x10, 0xD6, 0x01 };
      boot(c, sizeof(c), 0, 0x8000); run(2);
      CHECK(g.a == 0x0F, "SUB: A is %02X, expected 0F", g.a);
      CHECK((g.f & FN_) && (g.f & FH_) && !(g.f & FC_),
            "SUB 10-01: flags %02X, expected N H", g.f); }

    { static const uint8_t c[] = { 0x3E, 0x42, 0xFE, 0x42 };
      boot(c, sizeof(c), 0, 0x8000); run(2);
      CHECK(g.a == 0x42, "CP changed A to %02X", g.a);
      CHECK((g.f & FZ_) && (g.f & FN_), "CP equal: flags %02X, expected Z N", g.f); }

    { static const uint8_t c[] = { 0x37, 0x3E, 0xFF, 0x3C };
      boot(c, sizeof(c), 0, 0x8000); run(3);
      CHECK(g.a == 0 && (g.f & FZ_) && (g.f & FC_),
            "INC wrap: A=%02X flags=%02X, carry should have survived", g.a, g.f); }

    { static const uint8_t c[] = { 0x3E, 0x00, 0x07 };
      boot(c, sizeof(c), 0, 0x8000); run(2);
      CHECK(!(g.f & FZ_), "RLCA set Z; on this chip it never does (flags %02X)", g.f); }
    { static const uint8_t c[] = { 0x3E, 0x00, 0xCB, 0x07 };
      boot(c, sizeof(c), 0, 0x8000); run(2);
      CHECK(g.f & FZ_, "CB RLC A on zero did not set Z (flags %02X)", g.f); }

    { static const uint8_t c[] = { 0x01, 0xFF, 0xFF, 0xC5, 0xF1 };
      boot(c, sizeof(c), 0, 0x8000); run(3);
      CHECK((g.f & 0x0F) == 0, "POP AF kept the low nibble of F (%02X)", g.f); }

    { static const uint8_t c[] = { 0x31, 0xFF, 0x0F, 0xE8, 0x01 };
      boot(c, sizeof(c), 0, 0x8000); run(2);
      CHECK(g.sp == 0x1000, "ADD SP,1: SP is %04X", g.sp);
      CHECK((g.f & FH_) && (g.f & FC_) && !(g.f & FZ_),
            "ADD SP,1 from 0FFF: flags %02X, expected H and C from the low byte", g.f); }

    { static const uint8_t c[] = { 0x21, 0xFF, 0x0F, 0x01, 0x01, 0x00, 0x09 };
      boot(c, sizeof(c), 0, 0x8000); g.f = FZ_; run(3);
      CHECK(g.h == 0x10 && g.l == 0x00, "ADD HL,BC: HL is %02X%02X", g.h, g.l);
      CHECK((g.f & FH_) && (g.f & FZ_), "ADD HL: flags %02X, Z should survive", g.f); }

    { static const uint8_t c[] = { 0x21, 0x00, 0xC0, 0x3E, 0xAB, 0x22 };
      boot(c, sizeof(c), 0, 0x8000); run(3);
      CHECK(gb_rd(&g, 0xC000) == 0xAB, "LD (HL+),A stored %02X", gb_rd(&g, 0xC000));
      CHECK(g.h == 0xC0 && g.l == 0x01, "LD (HL+),A left HL at %02X%02X", g.h, g.l); }
}

static void memory_behaves(void) {
    boot(0, 0, 0, 0x8000);

    gb_wr(&g, 0xC123, 0x5A);
    CHECK(gb_rd(&g, 0xE123) == 0x5A, "echo RAM does not mirror work RAM");
    gb_wr(&g, 0xE456, 0xA5);
    CHECK(gb_rd(&g, 0xC456) == 0xA5, "a write to echo RAM did not reach work RAM");

    CHECK(gb_rd(&g, 0xFEB0) == 0xFF, "the unusable region read %02X, not FF",
          gb_rd(&g, 0xFEB0));

    uint8_t before = gb_rd(&g, 0x0200);
    gb_wr(&g, 0x0200, (uint8_t)(before ^ 0xFF));
    CHECK(gb_rd(&g, 0x0200) == before, "a write landed in ROM");

    g.buttons = GB_A | GB_RIGHT;
    gb_wr(&g, 0xFF00, 0x10);
    CHECK((gb_rd(&g, 0xFF00) & 0x01) == 0, "right is held but reads as released");
    gb_wr(&g, 0xFF00, 0x20);
    CHECK((gb_rd(&g, 0xFF00) & 0x01) == 0, "A is held but reads as released");
    g.buttons = 0;
    CHECK((gb_rd(&g, 0xFF00) & 0x0F) == 0x0F, "nothing is held and something reads pressed");

    for (int i = 0; i < 0xA0; i++) gb_wr(&g, (uint16_t)(0xC200 + i), (uint8_t)i);
    gb_wr(&g, 0xFF46, 0xC2);
    int bad = 0;
    for (int i = 0; i < 0xA0; i++) if (g.oam[i] != (uint8_t)i) bad++;
    CHECK(bad == 0, "OAM DMA got %d of 160 bytes wrong", bad);
}

static void banking_works(void) {
    boot(0, 0, 0x01, 0x20000);
    for (int b = 0; b < 8; b++) rom[b * 0x4000] = (uint8_t)(0xB0 + b);

    for (int b = 1; b < 8; b++) {
        gb_wr(&g, 0x2000, (uint8_t)b);
        uint8_t got = gb_rd(&g, 0x4000);
        CHECK(got == 0xB0 + b, "MBC1 bank %d read %02X, expected %02X", b, got, 0xB0 + b);
    }
    gb_wr(&g, 0x2000, 0x00);
    CHECK(gb_rd(&g, 0x4000) == 0xB1, "MBC1 bank 0 did not alias to bank 1");

    gb_wr(&g, 0x0000, 0x00);
    gb_wr(&g, 0xA000, 0x77);
    CHECK(gb_rd(&g, 0xA000) == 0xFF, "disabled cartridge RAM answered a read");
    gb_wr(&g, 0x0000, 0x0A);
    gb_wr(&g, 0xA000, 0x77);
    CHECK(gb_rd(&g, 0xA000) == 0x77, "enabled cartridge RAM lost a write");

    boot(0, 0, 0x19, 0x20000);
    for (int b = 0; b < 8; b++) rom[b * 0x4000] = (uint8_t)(0xC0 + b);
    gb_wr(&g, 0x2000, 0x03);
    CHECK(gb_rd(&g, 0x4000) == 0xC3, "MBC5 low bank register");
    gb_wr(&g, 0x2000, 0x00);
    CHECK(gb_rd(&g, 0x4000) == 0xC0, "MBC5 bank 0 should be selectable and is not");
}

static void timer_counts(void) {
    boot(0, 0, 0, 0x8000);

    gb_wr(&g, 0xFF07, 0x05);
    gb_wr(&g, 0xFF05, 0x00);
    gb_timer_step(&g, 16 * 100);
    CHECK(g.io[R_TIMA] == 100, "TIMA counted %d in 100 periods", g.io[R_TIMA]);

    gb_wr(&g, 0xFF07, 0x00);
    gb_wr(&g, 0xFF05, 0x00);
    gb_timer_step(&g, 16 * 100);
    CHECK(g.io[R_TIMA] == 0, "a disabled timer counted to %d", g.io[R_TIMA]);

    gb_wr(&g, 0xFF07, 0x05);
    gb_wr(&g, 0xFF06, 0x42);
    gb_wr(&g, 0xFF05, 0xFF);
    g.io[R_IF] = 0;
    gb_timer_step(&g, 16);
    CHECK(g.io[R_TIMA] == 0x42, "TIMA reloaded %02X, expected TMA (42)", g.io[R_TIMA]);
    CHECK(g.io[R_IF] & 0x04, "the timer overflowed without raising its interrupt");

    gb_wr(&g, 0xFF07, 0x00);
    g.io[R_DIV] = 0; g.div_t = 0;
    gb_timer_step(&g, 256 * 5);
    CHECK(g.io[R_DIV] == 5, "DIV counted %d in 5 periods", g.io[R_DIV]);
    gb_wr(&g, 0xFF04, 0x99);
    CHECK(g.io[R_DIV] == 0, "a write to DIV did not reset it");
}

static void frame_timing(void) {
    boot(0, 0, 0, 0x8000);
    g.io[R_LCDC] = 0x80;

    g.io[R_IF] = 0;
    int t = 0;
    while (!g.frame_ready && t < GB_FRAME_T * 3) { gb_ppu_step(&g, 4); t += 4; }
    CHECK(g.frame_ready, "the PPU never finished a frame");
    CHECK(g.io[R_IF] & 0x01, "a frame ended without a vblank interrupt");
    CHECK(t >= GB_LINE_T * GB_H && t <= GB_LINE_T * (GB_H + 1),
          "vblank arrived after %d T-states; line 144 is at %d", t, GB_LINE_T * GB_H);

    g.frame_ready = 0;
    int t2 = 0;
    while (!g.frame_ready && t2 < GB_FRAME_T * 3) { gb_ppu_step(&g, 4); t2 += 4; }
    CHECK(t2 >= GB_FRAME_T - 8 && t2 <= GB_FRAME_T + 8,
          "the second frame took %d T-states, expected %d", t2, GB_FRAME_T);
}

static void render_one_frame(void) {
    g.frame_ready = 0;
    for (int t = 0; t < GB_FRAME_T && !g.frame_ready; t += 4) gb_ppu_step(&g, 4);
}

static void ppu_draws(void) {
    boot(0, 0, 0, 0x8000);
    g.io[R_LCDC] = 0x91;
    g.io[R_BGP]  = 0xE4;
    g.io[R_SCX]  = 0;
    g.io[R_SCY]  = 0;
    g.io[R_LY]   = 0;
    g.line_t     = 0;

    for (int r = 0; r < 8; r++) {
        gb_wr(&g, (uint16_t)(0x8010 + r * 2),     0xF0);
        gb_wr(&g, (uint16_t)(0x8010 + r * 2 + 1), 0x0F);
    }
    for (int i = 0; i < 32 * 32; i++) gb_wr(&g, (uint16_t)(0x9800 + i), 1);

    render_one_frame();

    int bad = 0;
    for (int x = 0; x < 8; x++) {
        if (g.fb[x] != 1) bad++;
        if (g.fb[8 + x] != 1) bad++;
    }
    CHECK(g.fb[0] == 1 && g.fb[3] == 1, "left half of the tile: got %d %d, expected 1",
          g.fb[0], g.fb[3]);
    CHECK(g.fb[4] == 2 && g.fb[7] == 2, "right half of the tile: got %d %d, expected 2",
          g.fb[4], g.fb[7]);
    (void)bad;

    g.io[R_BGP] = 0x1B;
    render_one_frame();
    CHECK(g.fb[0] == 2, "BGP is not being applied (got %d, expected 2)", g.fb[0]);
    CHECK(g.fb[4] == 1, "BGP is not being applied to colour 2 (got %d)", g.fb[4]);

    g.io[R_BGP] = 0xE4;
    g.io[R_SCX] = 4;
    render_one_frame();
    CHECK(g.fb[0] == 2, "SCX=4 should start mid-tile (got %d, expected 2)", g.fb[0]);
    g.io[R_SCX] = 0;

    g.io[R_LCDC] = 0x90;
    render_one_frame();
    CHECK(g.fb[0] == 0, "LCDC bit 0 clear should blank the background (got %d)", g.fb[0]);
}

static void sprites_have_priority(void) {
    boot(0, 0, 0, 0x8000);
    g.io[R_LCDC] = 0x93;
    g.io[R_BGP]  = 0xE4;
    g.io[R_OBP0] = 0xE4;
    g.io[R_LY] = 0; g.line_t = 0;

    for (int r = 0; r < 8; r++) {
        gb_wr(&g, (uint16_t)(0x8010 + r * 2),     0xFF);
        gb_wr(&g, (uint16_t)(0x8010 + r * 2 + 1), 0x00);
    }
    for (int r = 0; r < 8; r++) {
        gb_wr(&g, (uint16_t)(0x8020 + r * 2),     0xFF);
        gb_wr(&g, (uint16_t)(0x8020 + r * 2 + 1), 0xFF);
    }
    for (int i = 0; i < 32 * 32; i++) gb_wr(&g, (uint16_t)(0x9800 + i), 1);

    g.oam[0] = 16; g.oam[1] = 8; g.oam[2] = 2; g.oam[3] = 0x00;
    render_one_frame();
    CHECK(g.fb[0] == 3, "a foreground sprite did not cover the background (got %d)", g.fb[0]);

    g.oam[3] = 0x80;
    render_one_frame();
    CHECK(g.fb[0] == 1, "a background-priority sprite drew over colour 1 (got %d)", g.fb[0]);

    for (int r = 0; r < 8; r++) gb_wr(&g, (uint16_t)(0x8010 + r * 2), 0x00);
    render_one_frame();
    CHECK(g.fb[0] == 3, "a background-priority sprite was hidden by colour 0 (got %d)",
          g.fb[0]);

    for (int r = 0; r < 8; r++) {
        gb_wr(&g, (uint16_t)(0x8020 + r * 2),     0x00);
        gb_wr(&g, (uint16_t)(0x8020 + r * 2 + 1), 0x00);
    }
    for (int r = 0; r < 8; r++) gb_wr(&g, (uint16_t)(0x8010 + r * 2), 0xFF);
    g.oam[3] = 0x00;
    render_one_frame();
    CHECK(g.fb[0] == 1, "colour 0 of a sprite was drawn (got %d, expected the bg)", g.fb[0]);
}

static void interrupts_dispatch(void) {
    static const uint8_t code[] = { 0xFB, 0x00, 0x00, 0x00 };
    boot(code, sizeof(code), 0, 0x8000);
    g.sp = 0xFFFE;
    g.ie = 0x01;
    g.io[R_IF] = 0x01;

    gb_step(&g);
    CHECK(g.ime == 0, "EI enabled interrupts immediately; it is delayed by one");
    gb_step(&g);
    CHECK(g.ime == 1, "EI never took effect");
    gb_step(&g);
    CHECK(g.pc == 0x40, "vblank went to %04X, expected 0040", g.pc);
    CHECK(g.ime == 0, "IME was not cleared on dispatch");
    CHECK((g.io[R_IF] & 0x01) == 0, "the IF bit was not cleared on dispatch");
    CHECK(g.sp == 0xFFFC, "the return address was not pushed (SP %04X)", g.sp);

    boot(0, 0, 0, 0x8000);
    g.ime = 1; g.ie = 0x00; g.io[R_IF] = 0x1F;
    uint16_t pc = g.pc;
    gb_step(&g);
    CHECK(g.pc != 0x40 && g.pc != 0x48, "an interrupt masked off in IE was taken anyway");
    (void)pc;

    boot(0, 0, 0, 0x8000);
    g.halted = 1; g.ime = 0; g.ie = 0x04; g.io[R_IF] = 0x04;
    gb_step(&g);
    CHECK(g.halted == 0, "a pending interrupt did not wake the CPU out of HALT");
}

static void apu_produces_samples(void) {
    boot(0, 0, 0, 0x8000);
    gb_audio_r = gb_audio_w = 0;

    gb_wr(&g, 0xFF26, 0x80);
    gb_wr(&g, 0xFF25, 0xFF);
    gb_wr(&g, 0xFF24, 0x77);
    gb_wr(&g, 0xFF11, 0x80);
    gb_wr(&g, 0xFF12, 0xF0);
    gb_wr(&g, 0xFF13, 0x00);
    gb_wr(&g, 0xFF14, 0x87);

    CHECK(g.apu.ch1.on, "channel 1 did not switch on when triggered");

    for (int i = 0; i < 4096; i++) gb_apu_step(&g, 64);

    int n = gb_audio_w - gb_audio_r;
    if (n < 0) n += GB_AUDIO_RING;
    CHECK(n > 0, "the APU produced no samples at all");

    int nonzero = 0, peak = 0;
    for (int i = 0; i < n; i++) {
        int v = gb_audio[((gb_audio_r + i) % GB_AUDIO_RING) * 2];
        if (v) nonzero++;
        if (v > peak) peak = v;
    }
    CHECK(nonzero > n / 8, "a square wave at full volume was silent %d%% of the time",
          100 - (nonzero * 100 / (n ? n : 1)));
    CHECK(peak > 1000, "peak amplitude was only %d; the mix is far too quiet", peak);

    gb_wr(&g, 0xFF26, 0x00);
    CHECK(!g.apu.ch1.on, "channel 1 survived the APU being switched off");
}

static void a_real_program_runs(void) {
    static const uint8_t prog[] = {
          0x21, 0x10, 0x80,
          0x06, 0x08,
          0x3E, 0xFF,
          0x22,
          0x3E, 0x00,
          0x22,
          0x05,
          0x20, 0xF7,
          0x21, 0x00, 0x98,
          0x01, 0x00, 0x04,
          0x3E, 0x01,
          0x22,
          0x0B,
          0x78,
          0xB1,
          0x20, 0xF8,
          0x3E, 0xE4,
          0xE0, 0x47,
          0x3E, 0x91,
          0xE0, 0x40,
          0x18, 0xFE,
    };
    boot(prog, sizeof(prog), 0x00, 0x8000);

    for (int f = 0; f < 12; f++) gb_run_frame(&g, GB_FRAME_T * 2);

    CHECK(g.pc == 0x174, "the program ended up at %04X, not in its final loop", g.pc);
    CHECK(g.vram[0x0010] == 0xFF, "the tile never reached VRAM (8010 = %02X)",
          g.vram[0x0010]);
    CHECK(gb_rd(&g, 0x9800) == 0x01, "the tile map was not filled (9800 = %02X)",
          gb_rd(&g, 0x9800));

    int wrong = 0;
    for (int i = 0; i < GB_W * GB_H; i++) if (g.fb[i] != 1) wrong++;
    CHECK(wrong == 0, "%d of %d pixels are not shade 1; the screen should be "
                      "solid", wrong, GB_W * GB_H);

    int64_t per = g.cyc / 12;
    CHECK(per > GB_FRAME_T - 2000 && per < GB_FRAME_T + 2000,
          "twelve frames averaged %lld T-states each, expected about %d",
          (long long)per, GB_FRAME_T);
}

int main(void) {
    printf("gameboy: DAA\n");        daa_matches();
    printf("gameboy: flags\n");      flags_are_right();
    printf("gameboy: memory\n");     memory_behaves();
    printf("gameboy: banking\n");    banking_works();
    printf("gameboy: timer\n");      timer_counts();
    printf("gameboy: frame\n");      frame_timing();
    printf("gameboy: ppu\n");        ppu_draws();
    printf("gameboy: sprites\n");    sprites_have_priority();
    printf("gameboy: interrupts\n"); interrupts_dispatch();
    printf("gameboy: apu\n");        apu_produces_samples();
    printf("gameboy: a real program\n"); a_real_program_runs();

    if (fails) { printf("%d check(s) failed\n", fails); return 1; }
    printf("gameboy host tests passed\n");
    return 0;
}

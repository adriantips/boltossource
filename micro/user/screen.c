// The screen server: text on the framebuffer the kernel mapped for it, and a
// copy down the serial line (ports 0x3F8..0x3FF are its, and only its).
#include "lib.h"

extern const unsigned char font8x8_basic[128][8];

#define FG 0xD8DEE9
#define BG 0x14181E
#define CW 8
#define CH 16

static uint32_t *fb;
static uint32_t pitch, cols, rows, cx, cy;

static void serial(char c) {
    if (c == '\n') serial('\r');
    for (int i = 0; i < 100000 && !(inb(0x3FD) & 0x20); i++) { }
    outb(0x3F8, (uint8_t)c);
}

static void cell(uint32_t x, uint32_t y, char c) {
    const unsigned char *g = font8x8_basic[(unsigned char)c & 127];
    for (int r = 0; r < CH; r++) {
        uint32_t *p = fb + (uint64_t)(y * CH + r) * pitch + x * CW;
        unsigned bits = g[r / 2];
        for (int b = 0; b < CW; b++) p[b] = (bits >> b) & 1 ? FG : BG;
    }
}

static void clear(void) {
    for (uint32_t y = 0; y < rows * CH; y++)
        for (uint32_t x = 0; x < cols * CW; x++) fb[(uint64_t)y * pitch + x] = BG;
    cx = cy = 0;
}

static void put(char c) {
    serial(c);
    if (!fb) return;
    if (c == '\n') { cx = 0; cy++; }
    else if (c == '\b') { if (cx) cell(--cx, cy, ' '); }
    else if (c >= 32) { cell(cx, cy, c); if (++cx == cols) { cx = 0; cy++; } }
    if (cy == rows) {                       // scroll one line
        memmove(fb, fb + (uint64_t)CH * pitch, (uint64_t)(rows - 1) * CH * pitch * 4);
        for (uint32_t x = 0; x < cols; x++) cell(x, rows - 1, ' ');
        cy = rows - 1;
    }
}

int main(void) {
    int ex = AllocExch();
    RegisterSvc("SCREEN", ex);
    sysinfo_t si;
    Info(&si);
    if (si.fb_w && MapFb() == 0) {
        fb = (uint32_t *)FB_VA;
        pitch = si.fb_pitch / 4;
        cols = si.fb_w / CW;
        rows = si.fb_h / CH;
        clear();
    }
    for (;;) {
        msg_t m;
        char buf[RQ_DATA];
        if (WaitMsg(ex, &m) || TAG(m) != TAG_REQUEST) continue;
        int n = ReadReq(RQ_ID(m), buf, sizeof buf);
        if (m.w[1] == 0) for (int i = 0; i < n; i++) put(buf[i]);
        else if (m.w[1] == 1 && fb) clear();
        Respond(RQ_ID(m), 0, 0, 0);
    }
}

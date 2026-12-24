// Draws our letters once, so the kernel can write a nice line on the screen before there's a desktop.
//   clang -framework CoreText -framework CoreGraphics -framework Foundation thunder/tools/letters.m -o /tmp/letters && /tmp/letters assets/fonts/Inter.ttf 22 > thunder/kernel/letters.h
#import <CoreText/CoreText.h>
#import <Foundation/Foundation.h>
int main(int c, char **v) {
    int px = atoi(v[2]), h = px * 5 / 4, base = px * 13 / 40; CFURLRef u = CFURLCreateFromFileSystemRepresentation(0, (UInt8 *)v[1], strlen(v[1]), 0); CTFontDescriptorRef d = (CTFontDescriptorRef)CFArrayGetValueAtIndex(CTFontManagerCreateFontDescriptorsFromURL(u), 0);
    CTFontRef f = CTFontCreateWithFontDescriptor(d, px, 0); int at[96], wd[96], n = 0; static uint8_t out[1 << 16];
    for (int i = 0; i < 95; i++) {
        UniChar ch = 32 + i; CGGlyph g; CTFontGetGlyphsForCharacters(f, &ch, &g, 1); CGSize s; CTFontGetAdvancesForGlyphs(f, kCTFontOrientationDefault, &g, &s, 1); int w = (int)ceil(s.width), row = (w + 1) / 2; at[i] = n; wd[i] = w;
        uint8_t *b = calloc(w, h); CGContextRef x = CGBitmapContextCreate(b, w, h, 8, w, 0, kCGImageAlphaOnly); CGContextSetGrayFillColor(x, 1, 1); CGPoint p = { (w - s.width) / 2, base }; CTFontDrawGlyphs(f, &g, &p, 1, x); CGContextFlush(x);
        for (int y = 0; y < h; y++) for (int k = 0; k < row; k++) { int a = b[y * w + k * 2] >> 4, z = k * 2 + 1 < w ? b[y * w + k * 2 + 1] >> 4 : 0; out[n++] = a << 4 | z; }
        CGContextRelease(x); free(b);
    }
    printf("// Inter at %d pixels, 16 shades, from space to ~. Made by tools/letters.m\n#pragma once\n#define LET_H %d\n#define LET_BASE %d\nstatic const unsigned char let_w[95] = {", px, h, h - base); for (int i = 0; i < 95; i++) printf("%s%d", i ? "," : "", wd[i]);
    printf("};\nstatic const unsigned short let_at[95] = {"); for (int i = 0; i < 95; i++) printf("%s%d", i ? "," : "", at[i]); printf("};\nstatic const unsigned char let_px[%d] = {", n); for (int i = 0; i < n; i++) printf("%s%s%d", i ? "," : "", i % 64 ? "" : "\n", out[i]); printf("\n};\n"); fprintf(stderr, "%d bytes\n", n); return 0;
}

#include "crypt.h"
typedef unsigned __int128 u128;
static inline u64 g8(const u8 *p) { u64 v; memcpy(&v, p, 8); return v; }
static inline u32 rl(u32 v, int n) { return v << n | v >> (32 - n); }

// ---- BLAKE2s
static const u32 iv[8] = { 0x6A09E667, 0xBB67AE85, 0x3C6EF372, 0xA54FF53A, 0x510E527F, 0x9B05688C, 0x1F83D9AB, 0x5BE0CD19 };
static const u8 sig[10][16] = { { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 }, { 14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3 }, { 11, 8, 12, 0, 5, 2, 15, 13, 10, 14, 3, 6, 7, 1, 9, 4 }, { 7, 9, 3, 1, 13, 12, 11, 14, 2, 6, 5, 10, 4, 0, 15, 8 }, { 9, 0, 5, 7, 2, 4, 10, 15, 14, 1, 11, 12, 6, 8, 3, 13 },
    { 2, 12, 6, 10, 0, 11, 8, 3, 4, 13, 7, 5, 15, 14, 1, 9 }, { 12, 5, 1, 15, 14, 13, 4, 10, 0, 7, 6, 3, 9, 2, 8, 11 }, { 13, 11, 7, 14, 12, 1, 3, 9, 5, 0, 15, 4, 8, 6, 2, 10 }, { 6, 15, 14, 9, 11, 3, 0, 8, 12, 2, 13, 7, 1, 4, 10, 5 }, { 10, 2, 8, 4, 7, 6, 1, 5, 15, 11, 9, 14, 3, 12, 13, 0 } };
static void b2s_mix(struct b2s *s, const u8 *b, int last) {
    u32 m[16], v[16]; memcpy(m, b, 64); for (int i = 0; i < 8; i++) { v[i] = s->h[i]; v[i + 8] = iv[i]; } v[12] ^= (u32)s->t; v[13] ^= (u32)(s->t >> 32); if (last) v[14] = ~v[14];
#define G(r, i, a, b, c, d) a += b + m[sig[r][2 * i]]; d = rl(d ^ a, 16); c += d; b = rl(b ^ c, 20); a += b + m[sig[r][2 * i + 1]]; d = rl(d ^ a, 24); c += d; b = rl(b ^ c, 25);
    for (int r = 0; r < 10; r++) { G(r, 0, v[0], v[4], v[8], v[12]) G(r, 1, v[1], v[5], v[9], v[13]) G(r, 2, v[2], v[6], v[10], v[14]) G(r, 3, v[3], v[7], v[11], v[15]) G(r, 4, v[0], v[5], v[10], v[15]) G(r, 5, v[1], v[6], v[11], v[12]) G(r, 6, v[2], v[7], v[8], v[13]) G(r, 7, v[3], v[4], v[9], v[14]) }
#undef G
    for (int i = 0; i < 8; i++) s->h[i] ^= v[i] ^ v[i + 8];
}
void b2s_init(struct b2s *s, u32 out, const void *key, u32 kl) { memset(s, 0, sizeof *s); memcpy(s->h, iv, 32); s->h[0] ^= 0x01010000 ^ kl << 8 ^ out; s->out = out; if (kl) { memcpy(s->b, key, kl); s->n = 64; } }
void b2s_add(struct b2s *s, const void *p, u64 n) { const u8 *b = p; while (n) { if (s->n == 64) { s->t += 64; b2s_mix(s, s->b, 0); s->n = 0; } u64 k = MIN(n, (u64)(64 - s->n)); memcpy(s->b + s->n, b, k); s->n += (u32)k; b += k; n -= k; } }
void b2s_end(struct b2s *s, void *o) { s->t += s->n; memset(s->b + s->n, 0, 64 - s->n); b2s_mix(s, s->b, 1); memcpy(o, s->h, s->out); memset(s, 0, sizeof *s); }
void b2s(void *o, u32 out, const void *key, u32 kl, const void *a, u64 an, const void *b, u64 bn) { struct b2s s; b2s_init(&s, out, key, kl); b2s_add(&s, a, an); b2s_add(&s, b, bn); b2s_end(&s, o); }

// ---- Curve25519, five pieces of 51 bits
typedef u64 fe[5];
#define M51 0x7FFFFFFFFFFFFull
static void fmul(fe o, const fe a, const fe b) {
    u64 b1 = b[1] * 19, b2 = b[2] * 19, b3 = b[3] * 19, b4 = b[4] * 19;
    u128 r0 = (u128)a[0] * b[0] + (u128)a[1] * b4 + (u128)a[2] * b3 + (u128)a[3] * b2 + (u128)a[4] * b1, r1 = (u128)a[0] * b[1] + (u128)a[1] * b[0] + (u128)a[2] * b4 + (u128)a[3] * b3 + (u128)a[4] * b2;
    u128 r2 = (u128)a[0] * b[2] + (u128)a[1] * b[1] + (u128)a[2] * b[0] + (u128)a[3] * b4 + (u128)a[4] * b3, r3 = (u128)a[0] * b[3] + (u128)a[1] * b[2] + (u128)a[2] * b[1] + (u128)a[3] * b[0] + (u128)a[4] * b4, r4 = (u128)a[0] * b[4] + (u128)a[1] * b[3] + (u128)a[2] * b[2] + (u128)a[3] * b[1] + (u128)a[4] * b[0];
    r1 += (u64)(r0 >> 51); r2 += (u64)(r1 >> 51); r3 += (u64)(r2 >> 51); r4 += (u64)(r3 >> 51); u64 c = (u64)(r4 >> 51);
    o[0] = ((u64)r0 & M51) + c * 19; o[1] = (u64)r1 & M51; o[2] = (u64)r2 & M51; o[3] = (u64)r3 & M51; o[4] = (u64)r4 & M51; o[1] += o[0] >> 51; o[0] &= M51;
}
static void fadd(fe o, const fe a, const fe b) { for (int i = 0; i < 5; i++) o[i] = a[i] + b[i]; }
static void fsub(fe o, const fe a, const fe b) {      // plus 4p, so it never goes below zero
    o[0] = a[0] + 0x1FFFFFFFFFFFB4ull - b[0]; for (int i = 1; i < 5; i++) o[i] = a[i] + 0x1FFFFFFFFFFFFCull - b[i];
    for (int i = 0; i < 4; i++) { o[i + 1] += o[i] >> 51; o[i] &= M51; } o[0] += (o[4] >> 51) * 19; o[4] &= M51;
}
static void swap(u64 yes, fe a, fe b) { yes = 0 - yes; for (int i = 0; i < 5; i++) { u64 t = yes & (a[i] ^ b[i]); a[i] ^= t; b[i] ^= t; } }
void x25519(u8 out[32], const u8 k[32], const u8 p[32]) {
    u8 e[32]; memcpy(e, k, 32); e[0] &= 248; e[31] = (e[31] & 127) | 64;
    fe x = { g8(p) & M51, g8(p + 6) >> 3 & M51, g8(p + 12) >> 6 & M51, g8(p + 19) >> 1 & M51, g8(p + 24) >> 12 & M51 }, a = { 1 }, c = { 0 }, d = { 1 }, b, q, f, g, h; memcpy(b, x, sizeof b); static const fe k24 = { 121665 };
    u64 was = 0;
    for (int i = 254; i >= 0; i--) {      // the same steps whatever the bits are
        u64 bit = e[i >> 3] >> (i & 7) & 1; swap(was ^ bit, a, b); swap(was ^ bit, c, d); was = bit;
        fadd(q, a, c); fsub(a, a, c); fadd(c, b, d); fsub(b, b, d); fmul(d, q, q); fmul(f, a, a); fmul(a, c, a); fmul(c, b, q); fadd(q, a, c); fsub(a, a, c); fmul(b, a, a); fsub(g, d, f); fmul(h, g, k24); fadd(h, h, d); fmul(c, g, h); fmul(a, d, f); fmul(d, b, x); fmul(b, q, q);
    }
    swap(was, a, b); swap(was, c, d); fe v; memcpy(v, c, sizeof v); for (int i = 253; i >= 0; i--) { fmul(v, v, v); if (i != 2 && i != 4) fmul(v, v, c); }
    fmul(a, a, v); for (int k2 = 0; k2 < 2; k2++) { for (int i = 0; i < 4; i++) { a[i + 1] += a[i] >> 51; a[i] &= M51; } a[0] += (a[4] >> 51) * 19; a[4] &= M51; }
    u64 t = (a[0] + 19) >> 51; for (int i = 1; i < 5; i++) t = (a[i] + t) >> 51; a[0] += 19 * t; for (int i = 0; i < 4; i++) { a[i + 1] += a[i] >> 51; a[i] &= M51; } a[4] &= M51;
    u64 w[4] = { a[0] | a[1] << 51, a[1] >> 13 | a[2] << 38, a[2] >> 26 | a[3] << 25, a[3] >> 39 | a[4] << 12 }; memcpy(out, w, 32); memset(e, 0, 32); memset(v, 0, sizeof v);
}

// ---- ChaCha20 and Poly1305
#define Q(a, b, c, d) a += b; d = rl(d ^ a, 16); c += d; b = rl(b ^ c, 12); a += b; d = rl(d ^ a, 8); c += d; b = rl(b ^ c, 7);
static inline __attribute__((always_inline)) void rounds(u32 x[16]) { for (int i = 0; i < 10; i++) { Q(x[0], x[4], x[8], x[12]) Q(x[1], x[5], x[9], x[13]) Q(x[2], x[6], x[10], x[14]) Q(x[3], x[7], x[11], x[15]) Q(x[0], x[5], x[10], x[15]) Q(x[1], x[6], x[11], x[12]) Q(x[2], x[7], x[8], x[13]) Q(x[3], x[4], x[9], x[14]) } }
static const u32 sg[4] = { 0x61707865, 0x3320646E, 0x79622D32, 0x6B206574 };
void chacha_xor(const u8 key[32], u64 nonce, u32 ctr, u8 *p, u64 n) {
    u32 s[16], x[16]; memcpy(s, sg, 16); memcpy(s + 4, key, 32); s[12] = ctr; s[13] = 0; s[14] = (u32)nonce; s[15] = (u32)(nonce >> 32);
    for (; n; s[12]++) { memcpy(x, s, 64); rounds(x); for (int i = 0; i < 16; i++) x[i] += s[i];
        if (n >= 64) { for (int i = 0; i < 8; i++) { u64 v = g8(p + i * 8) ^ ((u64)x[2 * i + 1] << 32 | x[2 * i]); memcpy(p + i * 8, &v, 8); } p += 64; n -= 64; } else { for (u64 i = 0; i < n; i++) p[i] ^= ((u8 *)x)[i]; n = 0; } }
}
struct poly { u64 r[3], h[3], pad[2]; };
#define M44 0xFFFFFFFFFFFull
#define M42 0x3FFFFFFFFFFull
static void po_init(struct poly *s, const u8 k[32]) { u64 a = g8(k), b = g8(k + 8); s->r[0] = a & 0xFFC0FFFFFFFull; s->r[1] = (a >> 44 | b << 20) & 0xFFFFFC0FFFFull; s->r[2] = b >> 24 & 0x00FFFFFFC0Full; s->h[0] = s->h[1] = s->h[2] = 0; s->pad[0] = g8(k + 16); s->pad[1] = g8(k + 24); }
static void po_add(struct poly *s, const void *q, u64 n) {      // short ends are filled up with zeros, which is how the AEAD wants it
    const u8 *p = q; u64 r0 = s->r[0], r1 = s->r[1], r2 = s->r[2], s1 = r1 * 20, s2 = r2 * 20, h0 = s->h[0], h1 = s->h[1], h2 = s->h[2]; u8 e[16];
    while (n) {
        if (n < 16) { memset(e, 0, 16); memcpy(e, p, n); p = e; n = 16; }
        u64 a = g8(p), b = g8(p + 8); h0 += a & M44; h1 += (a >> 44 | b << 20) & M44; h2 += (b >> 24 & M42) | 1ull << 40;
        u128 d0 = (u128)h0 * r0 + (u128)h1 * s2 + (u128)h2 * s1, d1 = (u128)h0 * r1 + (u128)h1 * r0 + (u128)h2 * s2, d2 = (u128)h0 * r2 + (u128)h1 * r1 + (u128)h2 * r0;
        h0 = (u64)d0 & M44; d1 += (u64)(d0 >> 44); h1 = (u64)d1 & M44; d2 += (u64)(d1 >> 44); h2 = (u64)d2 & M42; h0 += (u64)(d2 >> 42) * 5; h1 += h0 >> 44; h0 &= M44; p += 16; n -= 16;
    }
    s->h[0] = h0; s->h[1] = h1; s->h[2] = h2;
}
static void po_end(struct poly *s, u8 o[16]) {
    u64 h0 = s->h[0], h1 = s->h[1], h2 = s->h[2], c, g0, g1, g2;
    for (int i = 0; i < 2; i++) { c = h1 >> 44; h1 &= M44; h2 += c; c = h2 >> 42; h2 &= M42; h0 += c * 5; c = h0 >> 44; h0 &= M44; h1 += c; }
    g0 = h0 + 5; c = g0 >> 44; g0 &= M44; g1 = h1 + c; c = g1 >> 44; g1 &= M44; g2 = h2 + c - (1ull << 42); c = (g2 >> 63) - 1; h0 = (h0 & ~c) | (g0 & c); h1 = (h1 & ~c) | (g1 & c); h2 = (h2 & ~c) | (g2 & c & M42);
    u128 v = (u128)(h0 | h1 << 44) + s->pad[0]; u64 lo = (u64)v, hi = (h1 >> 20 | h2 << 24) + s->pad[1] + (u64)(v >> 64); memcpy(o, &lo, 8); memcpy(o + 8, &hi, 8); memset(s, 0, sizeof *s);
}
static void tag(const u8 key[32], u64 nonce, const void *ad, u64 al, const u8 *p, u64 n, u8 o[16]) { u8 k[64] = { 0 }; struct poly s; u64 l[2] = { al, n }; chacha_xor(key, nonce, 0, k, 64); po_init(&s, k); po_add(&s, ad, al); po_add(&s, p, n); po_add(&s, l, 16); po_end(&s, o); memset(k, 0, 64); }
void seal(const u8 key[32], u64 nonce, const void *ad, u64 al, u8 *p, u64 n) { chacha_xor(key, nonce, 1, p, n); tag(key, nonce, ad, al, p, n, p + n); }
int unseal(const u8 key[32], u64 nonce, const void *ad, u64 al, u8 *p, u64 n) { u8 t[16], d = 0; tag(key, nonce, ad, al, p, n, t); for (int i = 0; i < 16; i++) d |= t[i] ^ p[n + (u64)i]; if (d) return -1; chacha_xor(key, nonce, 1, p, n); return 0; }
int xunseal(const u8 key[32], const u8 nonce[24], const void *ad, u64 al, u8 *p, u64 n) { u32 x[16], k[8]; memcpy(x, sg, 16); memcpy(x + 4, key, 32); memcpy(x + 12, nonce, 16); rounds(x); memcpy(k, x, 16); memcpy(k + 4, x + 12, 16); return unseal((u8 *)k, g8(nonce + 16), ad, al, p, n); }

// ---- the numbers in RFC 7693, 7748 and 8439. If one is off, there's no tunnel
static int hexis(const u8 *b, const char *h) { char t[3]; for (int i = 0; h[2 * i]; i++) { snprintf(t, 3, "%02x", b[i]); if (t[0] != h[2 * i] || t[1] != h[2 * i + 1]) return 0; } return 1; }
static void unhex(u8 *b, const char *h) { for (; *h; h += 2) { int v = 0; for (int i = 0; i < 2; i++) v = v << 4 | (h[i] > '9' ? h[i] - 'a' + 10 : h[i] - '0'); *b++ = (u8)v; } }
int crypt_test(void) {
    u8 o[32], k[32], p[32], b[160]; int bad = 0;
    b2s(o, 32, 0, 0, "abc", 3, "", 0); if (!hexis(o, "508c5e8c327c14e2e1a72ba34eeb452f37458b209ed63a294d999b4c86675982")) bad |= 1;
    unhex(k, "a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4"); unhex(p, "e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c"); x25519(o, k, p); if (!hexis(o, "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552")) bad |= 2;
    memset(p, 0, 32); p[0] = 9; x25519(o, p, p); if (!hexis(o, "422c8e7a6227d7bca1350b3e2bb7279f7897b87bb6854b783c60e80311ae3079")) bad |= 4;
    // RFC 8439 A.5, whose nonce starts with four zero bytes like ours
    unhex(k, "1c9240a5eb55d38af333888604f6b5f0473917c1402b80099dca5cbc207075c0"); static const char *msg = "Internet-Drafts are draft documents valid for a maximum of six m"; u8 ad[12]; unhex(ad, "f33388860000000000004e91");
    memcpy(b, msg, 64); seal(k, 0x0807060504030201ull, ad, 12, b, 64); if (!hexis(b, "64a0861575861af460f062c79be643bd5e805cfd345cf389f108670ac76c8cb24c6cfc18755d43eea09ee94e382d26b0bdb7b73c321b0100d4f03b7f355894cf")) bad |= 8;
    if (unseal(k, 0x0807060504030201ull, ad, 12, b, 64) || memcmp(b, msg, 64)) bad |= 16; seal(k, 7, ad, 12, b, 33); b[5] ^= 1; if (!unseal(k, 7, ad, 12, b, 33)) bad |= 32;
    return bad;
}

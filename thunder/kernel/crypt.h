#pragma once
#include "k.h"
// The four things WireGuard is made of. All written here, all checked against the published numbers.
struct b2s { u32 h[8]; u64 t; u32 n, out; u8 b[64]; };
void b2s_init(struct b2s *s, u32 out, const void *key, u32 kl), b2s_add(struct b2s *s, const void *p, u64 n), b2s_end(struct b2s *s, void *o);
void b2s(void *o, u32 out, const void *key, u32 kl, const void *a, u64 an, const void *b, u64 bn);
void x25519(u8 o[32], const u8 k[32], const u8 p[32]);
void chacha_xor(const u8 key[32], u64 nonce, u32 ctr, u8 *p, u64 n);
void seal(const u8 key[32], u64 nonce, const void *ad, u64 al, u8 *p, u64 n);         // in place, the tag goes behind it
int unseal(const u8 key[32], u64 nonce, const void *ad, u64 al, u8 *p, u64 n);        // n without the tag. 0: it's genuine
int xunseal(const u8 key[32], const u8 nonce[24], const void *ad, u64 al, u8 *p, u64 n);
int crypt_test(void);

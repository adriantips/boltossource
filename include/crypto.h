#pragma once
#include <stdint.h>

typedef struct {
    uint32_t h[8];
    uint64_t total;
    uint8_t  buf[64];
    uint32_t n;
} sha256_ctx;

void sha256_init(sha256_ctx *c);
void sha256_update(sha256_ctx *c, const void *data, uint32_t len);
void sha256_final(sha256_ctx *c, uint8_t out[32]);
void sha256(const void *data, uint32_t len, uint8_t out[32]);

void hmac_sha256(const uint8_t *key, uint32_t klen,
                 const uint8_t *msg, uint32_t mlen, uint8_t out[32]);

typedef struct {
    uint64_t h[8];
    uint64_t total;
    uint8_t  buf[128];
    uint32_t n;
} sha512_ctx;
void sha384_init(sha512_ctx *c);
void sha512_update(sha512_ctx *c, const void *data, uint32_t len);
void sha384_final(sha512_ctx *c, uint8_t out[48]);
void sha512_init(sha512_ctx *c);
void sha512_final(sha512_ctx *c, uint8_t out[64]);
void sha512(const void *data, uint32_t len, uint8_t out[64]);
void hmac_sha384(const uint8_t *key, uint32_t klen,
                 const uint8_t *msg, uint32_t mlen, uint8_t out[48]);

void pbkdf2_sha256(const void *pw, uint32_t pwlen,
                   const uint8_t *salt, uint32_t saltlen,
                   uint32_t rounds, uint8_t *out, uint32_t outlen);

extern const uint8_t aes_sbox[256];

typedef struct { uint8_t rk[176]; } aes128_ctx;
void aes128_init(aes128_ctx *c, const uint8_t key[16]);
void aes128_encrypt(const aes128_ctx *c, const uint8_t in[16], uint8_t out[16]);

typedef struct { uint8_t rk[240]; } aes256_ctx;
void aes256_init(aes256_ctx *c, const uint8_t key[32]);
void aes256_encrypt(const aes256_ctx *c, const uint8_t in[16], uint8_t out[16]);

void aes_gcm_seal(const uint8_t key[16], const uint8_t iv[12],
                  const uint8_t *aad, uint32_t aadlen,
                  const uint8_t *pt, uint32_t ptlen,
                  uint8_t *ct, uint8_t tag[16]);
int  aes_gcm_open(const uint8_t key[16], const uint8_t iv[12],
                  const uint8_t *aad, uint32_t aadlen,
                  const uint8_t *ct, uint32_t ctlen,
                  const uint8_t tag[16], uint8_t *pt);

void aes256_gcm_seal(const uint8_t key[32], const uint8_t iv[12],
                     const uint8_t *aad, uint32_t aadlen,
                     const uint8_t *pt, uint32_t ptlen,
                     uint8_t *ct, uint8_t tag[16]);
int  aes256_gcm_open(const uint8_t key[32], const uint8_t iv[12],
                     const uint8_t *aad, uint32_t aadlen,
                     const uint8_t *ct, uint32_t ctlen,
                     const uint8_t tag[16], uint8_t *pt);

void x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32]);
extern const uint8_t x25519_basepoint[32];

void p256_pub_from_priv(const uint8_t priv[32], uint8_t pub[65]);
void p256_clamp_priv(uint8_t priv[32]);
int  p256_ecdh(uint8_t out[32], const uint8_t priv[32], const uint8_t peer_pub[65]);
int  p256_ecdsa_sign(const uint8_t *hash, uint32_t hlen, const uint8_t priv[32],
                     const uint8_t nonce[32], uint8_t r_out[32], uint8_t s_out[32]);

int  p256_ecdsa_verify(const uint8_t *hash, uint32_t hlen,
                       const uint8_t pub[65], const uint8_t r[32], const uint8_t s[32]);

/* Ed25519 (RFC 8032): a 32-byte seed is the private key. */
void ed25519_pub_from_seed(const uint8_t seed[32], uint8_t pub[32]);
void ed25519_sign(const uint8_t seed[32], const uint8_t pub[32],
                  const uint8_t *msg, uint32_t len, uint8_t sig[64]);
int  ed25519_verify(const uint8_t pub[32], const uint8_t *msg, uint32_t len,
                    const uint8_t sig[64]);
void crypto_rand_bytes(void *out, uint32_t n);
void crypto_rand_stir(const void *extra, uint32_t len);

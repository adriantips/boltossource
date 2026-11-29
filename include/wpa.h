#pragma once
#include <stdint.h>
#include "crypto.h"

typedef struct {
    uint32_t h[5];
    uint64_t total;
    uint8_t  buf[64];
    uint32_t n;
} sha1_ctx;

void sha1_init(sha1_ctx *c);
void sha1_update(sha1_ctx *c, const void *data, uint32_t len);
void sha1_final(sha1_ctx *c, uint8_t out[20]);
void sha1(const void *data, uint32_t len, uint8_t out[20]);

void hmac_sha1(const uint8_t *key, uint32_t klen,
               const uint8_t *msg, uint32_t mlen, uint8_t out[20]);

void pbkdf2_sha1(const void *pw, uint32_t pwlen,
                 const uint8_t *salt, uint32_t saltlen,
                 uint32_t rounds, uint8_t *out, uint32_t outlen);

void aes128_decrypt(const aes128_ctx *c, const uint8_t in[16], uint8_t out[16]);

void aes_key_wrap(const uint8_t kek[16], const uint8_t *in, uint32_t n, uint8_t *out);
int  aes_key_unwrap(const uint8_t kek[16], const uint8_t *in, uint32_t n, uint8_t *out);

void aes_cmac(const uint8_t key[16], const uint8_t *msg, uint32_t len, uint8_t out[16]);

#define CCM_MIC_LEN 8
void aes_ccm_encrypt(const uint8_t key[16], const uint8_t nonce[13],
                     const uint8_t *aad, uint32_t aadlen,
                     const uint8_t *pt, uint32_t ptlen,
                     uint8_t *ct, uint8_t mic[CCM_MIC_LEN]);
int  aes_ccm_decrypt(const uint8_t key[16], const uint8_t nonce[13],
                     const uint8_t *aad, uint32_t aadlen,
                     const uint8_t *ct, uint32_t ctlen,
                     const uint8_t mic[CCM_MIC_LEN], uint8_t *pt);

#define WPA_PMK_LEN 32
#define WPA_PTK_LEN 48
#define WPA_KCK_LEN 16
#define WPA_KEK_LEN 16
#define WPA_TK_LEN  16
#define WPA_NONCE_LEN 32

void wpa_pmk(const char *passphrase, const char *ssid, uint8_t pmk[WPA_PMK_LEN]);

void wpa_prf(const uint8_t *key, uint32_t klen, const char *label,
             const uint8_t *data, uint32_t dlen, uint8_t *out, uint32_t outlen);

void wpa_ptk(const uint8_t pmk[WPA_PMK_LEN], const uint8_t aa[6], const uint8_t spa[6],
             const uint8_t anonce[WPA_NONCE_LEN], const uint8_t snonce[WPA_NONCE_LEN],
             uint8_t ptk[WPA_PTK_LEN]);

#define EAPOL_VERSION      2
#define EAPOL_TYPE_KEY     3
#define EAPOL_DESC_RSN     2

#define KI_DESC_VER    0x0007
#define KI_PAIRWISE    0x0008
#define KI_INSTALL     0x0040
#define KI_ACK         0x0080
#define KI_MIC         0x0100
#define KI_SECURE      0x0200
#define KI_ERROR       0x0400
#define KI_REQUEST     0x0800
#define KI_ENCRYPTED   0x1000

#define KI_VER_HMAC_SHA1 2
#define KI_VER_AES_CMAC  3

struct eapol_hdr {
    uint8_t  version;
    uint8_t  type;
    uint16_t length;
} __attribute__((packed));

struct eapol_key {
    uint8_t  desc_type;
    uint16_t key_info;
    uint16_t key_length;
    uint8_t  replay[8];
    uint8_t  nonce[WPA_NONCE_LEN];
    uint8_t  iv[16];
    uint8_t  rsc[8];
    uint8_t  id[8];
    uint8_t  mic[16];
    uint16_t data_len;
    uint8_t  data[];
} __attribute__((packed));

#define EAPOL_KEY_FIXED   95

void wpa_eapol_mic(const uint8_t kck[WPA_KCK_LEN], int ver,
                   const uint8_t *frame, uint32_t len, uint8_t mic[16]);
int  wpa_eapol_mic_ok(const uint8_t kck[WPA_KCK_LEN], int ver,
                      const uint8_t *frame, uint32_t len);

#define CCMP_HDR_LEN  8

int ccmp_encrypt(const uint8_t tk[WPA_TK_LEN], uint64_t pn,
                 const uint8_t *hdr, uint32_t hdrlen,
                 const uint8_t *pt, uint32_t ptlen,
                 uint8_t *out, uint32_t out_cap);

int ccmp_decrypt(const uint8_t tk[WPA_TK_LEN],
                 const uint8_t *frame, uint32_t len,
                 uint8_t *out, uint32_t out_cap, uint64_t *pn_out);

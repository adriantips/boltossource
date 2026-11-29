#pragma once
#include <stdint.h>

int tls_verify_chain(const uint8_t *certmsg, uint32_t len, const char *host,
                     uint8_t *spki_out, uint32_t *spki_len, uint32_t spki_cap);

int x509_verify_certverify(const uint8_t *spki, uint32_t spki_len, uint16_t sigalg,
                           const uint8_t *content, uint32_t clen,
                           const uint8_t *sig, uint32_t slen);

int  x509_add_root(const uint8_t *der, uint32_t len);
int  x509_root_count(void);

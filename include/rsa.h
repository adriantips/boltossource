#pragma once
#include <stdint.h>

int rsa_verify_pkcs1(const uint8_t *n, uint32_t nlen,
                     const uint8_t *e, uint32_t elen,
                     const uint8_t *sig, uint32_t siglen,
                     const uint8_t *hash, uint32_t hashlen, int h384);

int rsa_verify_pss(const uint8_t *n, uint32_t nlen,
                   const uint8_t *e, uint32_t elen,
                   const uint8_t *sig, uint32_t siglen,
                   const uint8_t *hash, uint32_t hashlen, int h384);

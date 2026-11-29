#pragma once
#include <stdint.h>

/* X.509 chain checks for TLS: hostname (with wildcards), validity dates, and each cert
 * signed by the next. With an empty trust store the root is left unverified. */
int tls_verify_chain(const uint8_t *certmsg, uint32_t len, const char *host,
                     uint8_t *spki_out, uint32_t *spki_len, uint32_t spki_cap);

/* Verify a TLS 1.3 CertificateVerify signature. spki is the leaf public key
 * (DER SubjectPublicKeyInfo); sigalg is the TLS SignatureScheme code; content
 * is the signed data (the 64-space + context-string + transcript-hash blob).
 * Returns 0 if the signature verifies. */
int x509_verify_certverify(const uint8_t *spki, uint32_t spki_len, uint16_t sigalg,
                           const uint8_t *content, uint32_t clen,
                           const uint8_t *sig, uint32_t slen);

/* Install a trust anchor (a root CA certificate, DER). Returns 0 on success. */
int  x509_add_root(const uint8_t *der, uint32_t len);
int  x509_root_count(void);

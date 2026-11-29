#include <stdint.h>
#include "tls.h"
#include "crypto.h"
#include "net.h"
#include "kheap.h"
#include "pit.h"
#include "string.h"
#include "kprintf.h"

#define TLS_DEBUG 0
#if TLS_DEBUG
#  define DBG(...) kprintf(__VA_ARGS__)
#else
#  define DBG(...) ((void)0)
#endif

#define REC_CCS    20
#define REC_ALERT  21
#define REC_HS     22
#define REC_APP    23
#define HS_CLIENT_HELLO  1
#define HS_SERVER_HELLO  2
#define HS_CERTIFICATE   11
#define HS_SKE           12
#define HS_CERT_REQ      13
#define HS_SHD           14
#define HS_CKE           16
#define HS_FINISHED      20
#define HS_NEW_TICKET    4
#define HS_ENC_EXT       8
#define HS_CERT_VERIFY   15

#define INBUF   18432
#define RECBUF  16700
#define HSBUF   18432
#define OUTBUF  16700

struct tls_conn {
    struct tcp_conn *tcp;
    int          established;

    uint8_t  cw_key[32], sw_key[32], cw_iv[4], sw_iv[4];
    uint64_t wseq, rseq;
    int      tx_secure, rx_secure;
    uint8_t  key_len;
    uint8_t  sha384;

    uint8_t  tls13;
    uint8_t  c_iv[12], s_iv[12];
    uint8_t  hs_c_secret[48], hs_s_secret[48];
    uint8_t  ms13[48];
    uint8_t  legacy_sid[32];

    uint8_t  client_random[32], server_random[32];
    uint8_t  master[48];
    uint8_t  kx_priv[32], kx_pub[32];
    uint8_t  ec_priv[32], ec_pub[65];

    sha256_ctx hs_hash;
    sha512_ctx hs_hash384;

    uint8_t  in[INBUF];   uint32_t in_len;
    uint8_t  rec[RECBUF];
    uint8_t  hs[HSBUF];   uint32_t hs_len, hs_off;
    uint8_t  out[OUTBUF];
    uint32_t app_off, app_len;
};

static inline uint64_t rdtsc(void) {
#if defined(__aarch64__)
    uint64_t v;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v));
    return v;
#else
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
#endif
}
static uint64_t rng_s;
static void rng_mix(void) {
    rng_s ^= rdtsc() ^ ((uint64_t)pit_ticks() << 21) ^ 0x9E3779B97F4A7C15ull;
    rng_s ^= rng_s << 13; rng_s ^= rng_s >> 7; rng_s ^= rng_s << 17;
}
static void rng_bytes(uint8_t *p, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) { rng_mix(); p[i] = (uint8_t)(rng_s >> 24); }
}

static void put16(uint8_t *p, uint16_t v) { p[0] = v >> 8; p[1] = v & 0xff; }
static void put_seq(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (56 - 8*i)); }

static void nonce13(uint8_t out[12], const uint8_t iv[12], uint64_t seq) {
    memcpy(out, iv, 12);
    for (int i = 0; i < 8; i++) out[11 - i] ^= (uint8_t)(seq >> (8 * i));
}

static void hmac_h(int h384, const uint8_t *key, uint32_t klen,
                   const uint8_t *msg, uint32_t mlen, uint8_t *out) {
    if (h384) hmac_sha384(key, klen, msg, mlen, out);
    else      hmac_sha256(key, klen, msg, mlen, out);
}
static void prf_h(int h384, const uint8_t *sec, uint32_t slen, const char *label,
                  const uint8_t *seed, uint32_t seedlen, uint8_t *out, uint32_t outlen) {
    uint32_t H = h384 ? 48 : 32;
    uint8_t ls[160]; uint32_t llen = (uint32_t)strlen(label);
    memcpy(ls, label, llen); memcpy(ls + llen, seed, seedlen);
    uint32_t lslen = llen + seedlen;
    uint8_t a[48]; hmac_h(h384, sec, slen, ls, lslen, a);
    uint32_t done = 0;
    while (done < outlen) {
        uint8_t in[48 + 160]; memcpy(in, a, H); memcpy(in + H, ls, lslen);
        uint8_t blk[48]; hmac_h(h384, sec, slen, in, H + lslen, blk);
        uint32_t n = outlen - done; if (n > H) n = H;
        memcpy(out + done, blk, n); done += n;
        hmac_h(h384, sec, slen, a, H, a);
    }
}

static void transcript_add(struct tls_conn *c, const uint8_t *body, uint32_t blen) {
    sha256_update(&c->hs_hash,    body - 4, 4 + blen);
    sha512_update(&c->hs_hash384, body - 4, 4 + blen);
}

static uint32_t transcript_digest(struct tls_conn *c, uint8_t out[48]) {
    if (c->sha384) { sha512_ctx s = c->hs_hash384; sha384_final(&s, out); return 48; }
    sha256_ctx s = c->hs_hash; sha256_final(&s, out); return 32;
}

static void hash_of(int h384, const uint8_t *msg, uint32_t mlen, uint8_t *out) {
    if (h384) { sha512_ctx s; sha384_init(&s); sha512_update(&s, msg, mlen); sha384_final(&s, out); }
    else      { sha256_ctx s; sha256_init(&s); sha256_update(&s, msg, mlen); sha256_final(&s, out); }
}
static void hkdf_extract(int h384, const uint8_t *salt, uint32_t slen,
                         const uint8_t *ikm, uint32_t ilen, uint8_t *out) {
    hmac_h(h384, salt, slen, ikm, ilen, out);
}
static void hkdf_expand(int h384, const uint8_t *prk,
                        const uint8_t *info, uint32_t ilen, uint8_t *out, uint32_t L) {
    uint32_t H = h384 ? 48 : 32;
    uint8_t t[48]; uint32_t tl = 0, done = 0; uint8_t ctr = 1;
    while (done < L) {
        uint8_t buf[48 + 300 + 1]; uint32_t n = 0;
        memcpy(buf, t, tl); n = tl;
        memcpy(buf + n, info, ilen); n += ilen;
        buf[n++] = ctr;
        hmac_h(h384, prk, H, buf, n, t); tl = H;
        uint32_t take = L - done; if (take > H) take = H;
        memcpy(out + done, t, take); done += take; ctr++;
    }
}
static void expand_label(int h384, const uint8_t *secret, const char *label,
                         const uint8_t *ctx, uint32_t clen, uint8_t *out, uint32_t L) {
    uint8_t info[2 + 1 + 6 + 32 + 1 + 48]; uint32_t p = 0;
    uint32_t ll = (uint32_t)strlen(label);
    info[p++] = (uint8_t)(L >> 8); info[p++] = (uint8_t)L;
    info[p++] = (uint8_t)(6 + ll);
    memcpy(info + p, "tls13 ", 6); p += 6;
    memcpy(info + p, label, ll); p += ll;
    info[p++] = (uint8_t)clen;
    if (clen) { memcpy(info + p, ctx, clen); p += clen; }
    hkdf_expand(h384, secret, info, p, out, L);
}
static void derive_secret(int h384, const uint8_t *secret, const char *label,
                          const uint8_t *thash, uint32_t hl, uint8_t *out) {
    expand_label(h384, secret, label, thash, hl, out, h384 ? 48 : 32);
}
static void traffic_keyiv(int h384, const uint8_t *secret, uint32_t keylen,
                          uint8_t *key, uint8_t iv[12]) {
    expand_label(h384, secret, "key", 0, 0, key, keylen);
    expand_label(h384, secret, "iv",  0, 0, iv, 12);
}

static int in_fill(struct tls_conn *c, uint32_t need, uint32_t timeout) {
    while (c->in_len < need) {
        if (c->in_len >= INBUF) return -1;
        int r = tcp_recv(c->tcp, c->in + c->in_len, INBUF - c->in_len, timeout);
        if (r <= 0) return r;
        c->in_len += (uint32_t)r;
    }
    return 1;
}
static void in_consume(struct tls_conn *c, uint32_t n) {
    memmove(c->in, c->in + n, c->in_len - n);
    c->in_len -= n;
}

static int record_read(struct tls_conn *c, uint8_t *type, uint8_t *out,
                       uint32_t *outlen, uint32_t timeout) {
    int r = in_fill(c, 5, timeout);
    if (r <= 0) return r;
    uint8_t t = c->in[0];
    uint32_t len = ((uint32_t)c->in[3] << 8) | c->in[4];
    if (len > 16384 + 2048) return -1;
    r = in_fill(c, 5 + len, timeout);
    if (r <= 0) return -1;

    uint8_t *p = c->in + 5;
    if (c->tls13 && c->rx_secure && t == REC_APP) {
        if (len < 16) return -1;
        uint32_t ctlen = len - 16;
        uint8_t nonce[12]; nonce13(nonce, c->s_iv, c->rseq);
        uint8_t aad[5]; memcpy(aad, c->in, 5);
        int bad = c->key_len == 32
            ? aes256_gcm_open(c->sw_key, nonce, aad, 5, p, ctlen, p + ctlen, out)
            : aes_gcm_open(c->sw_key, nonce, aad, 5, p, ctlen, p + ctlen, out);
        if (bad != 0) { DBG("tls: bad GCM tag (1.3)\n"); return -1; }
        c->rseq++;
        uint32_t L = ctlen;
        while (L > 0 && out[L - 1] == 0) L--;
        if (L == 0) return -1;
        *type = out[L - 1];
        *outlen = L - 1;
        in_consume(c, 5 + len);
        return 1;
    }
    if (c->rx_secure && (t == REC_HS || t == REC_APP || t == REC_ALERT)) {
        if (len < 8 + 16) return -1;
        uint32_t ctlen = len - 8 - 16;
        uint8_t nonce[12]; memcpy(nonce, c->sw_iv, 4); memcpy(nonce + 4, p, 8);
        uint8_t aad[13];
        put_seq(aad, c->rseq); aad[8] = t; aad[9] = 3; aad[10] = 3; put16(aad + 11, (uint16_t)ctlen);
        int bad = c->key_len == 32
            ? aes256_gcm_open(c->sw_key, nonce, aad, 13, p + 8, ctlen, p + 8 + ctlen, out)
            : aes_gcm_open(c->sw_key, nonce, aad, 13, p + 8, ctlen, p + 8 + ctlen, out);
        if (bad != 0) { DBG("tls: bad GCM tag\n"); return -1; }
        *outlen = ctlen; c->rseq++;
    } else {
        memcpy(out, p, len);
        *outlen = len;
    }
    *type = t;
    in_consume(c, 5 + len);
    return 1;
}

static int record_send_plain(struct tls_conn *c, uint8_t type, uint8_t minor,
                             const uint8_t *data, uint32_t len) {
    c->out[0] = type; c->out[1] = 3; c->out[2] = minor; put16(c->out + 3, (uint16_t)len);
    memcpy(c->out + 5, data, len);
    return tcp_send(c->tcp, c->out, 5 + len);
}

static int record_send_enc(struct tls_conn *c, uint8_t type,
                           const uint8_t *data, uint32_t len) {
    if (c->tls13) {
        uint8_t *p = c->out + 5;
        memcpy(p, data, len);
        p[len] = type;
        uint32_t inner = len + 1;
        uint32_t rlen = inner + 16;
        uint8_t nonce[12]; nonce13(nonce, c->c_iv, c->wseq);
        uint8_t aad[5] = { REC_APP, 3, 3, (uint8_t)(rlen >> 8), (uint8_t)rlen };
        if (c->key_len == 32) aes256_gcm_seal(c->cw_key, nonce, aad, 5, p, inner, p, p + inner);
        else                  aes_gcm_seal(c->cw_key, nonce, aad, 5, p, inner, p, p + inner);
        c->out[0] = REC_APP; c->out[1] = 3; c->out[2] = 3; put16(c->out + 3, (uint16_t)rlen);
        c->wseq++;
        return tcp_send(c->tcp, c->out, 5 + rlen);
    }
    uint8_t *p = c->out + 5;
    put_seq(p, c->wseq);
    uint8_t nonce[12]; memcpy(nonce, c->cw_iv, 4); memcpy(nonce + 4, p, 8);
    uint8_t aad[13];
    put_seq(aad, c->wseq); aad[8] = type; aad[9] = 3; aad[10] = 3; put16(aad + 11, (uint16_t)len);
    if (c->key_len == 32) aes256_gcm_seal(c->cw_key, nonce, aad, 13, data, len, p + 8, p + 8 + len);
    else                  aes_gcm_seal(c->cw_key, nonce, aad, 13, data, len, p + 8, p + 8 + len);
    uint32_t rlen = 8 + len + 16;
    c->out[0] = type; c->out[1] = 3; c->out[2] = 3; put16(c->out + 3, (uint16_t)rlen);
    c->wseq++;
    return tcp_send(c->tcp, c->out, 5 + rlen);
}

static int record_send(struct tls_conn *c, uint8_t type, const uint8_t *data, uint32_t len) {
    return c->tx_secure ? record_send_enc(c, type, data, len)
                        : record_send_plain(c, type, 3, data, len);
}

static int hs_next(struct tls_conn *c, uint8_t *mtype, uint8_t **body,
                   uint32_t *blen, uint32_t timeout) {
    for (;;) {
        if (c->hs_len - c->hs_off >= 4) {
            uint8_t *m = c->hs + c->hs_off;
            uint32_t ml = ((uint32_t)m[1] << 16) | ((uint32_t)m[2] << 8) | m[3];
            if (c->hs_len - c->hs_off >= 4 + ml) {
                *mtype = m[0]; *body = m + 4; *blen = ml;
                c->hs_off += 4 + ml;
                return 1;
            }
        }
        if (c->hs_off) { memmove(c->hs, c->hs + c->hs_off, c->hs_len - c->hs_off);
                         c->hs_len -= c->hs_off; c->hs_off = 0; }
        uint8_t t; uint32_t rl;
        int r = record_read(c, &t, c->rec, &rl, timeout);
        if (r <= 0) return r;
        if (t == REC_ALERT) { DBG("tls: alert level=%d desc=%d\n", c->rec[0], c->rec[1]); return -2; }
        if (t != REC_HS) return -3;
        if (c->hs_len + rl > HSBUF) return -1;
        memcpy(c->hs + c->hs_len, c->rec, rl);
        c->hs_len += rl;
    }
}

static uint32_t build_client_hello(struct tls_conn *c, const char *sni, uint8_t *buf) {
    uint32_t p = 0;
    buf[p++] = 3; buf[p++] = 3;
    memcpy(buf + p, c->client_random, 32); p += 32;
    buf[p++] = 32;
    memcpy(buf + p, c->legacy_sid, 32); p += 32;
    put16(buf + p, 12); p += 2;
    put16(buf + p, 0x1301); p += 2;
    put16(buf + p, 0x1302); p += 2;
    put16(buf + p, 0xC02B); p += 2;
    put16(buf + p, 0xC02F); p += 2;
    put16(buf + p, 0xC02C); p += 2;
    put16(buf + p, 0xC030); p += 2;
    buf[p++] = 1; buf[p++] = 0;

    uint32_t ext_len_at = p; p += 2;
    uint32_t ext0 = p;

    uint32_t hlen = (uint32_t)strlen(sni);
    put16(buf + p, 0x0000); p += 2;
    put16(buf + p, (uint16_t)(5 + hlen)); p += 2;
    put16(buf + p, (uint16_t)(3 + hlen)); p += 2;
    buf[p++] = 0;
    put16(buf + p, (uint16_t)hlen); p += 2;
    memcpy(buf + p, sni, hlen); p += hlen;

    put16(buf + p, 0x000a); p += 2; put16(buf + p, 8); p += 2;
    put16(buf + p, 6); p += 2;
    put16(buf + p, 0x001d); p += 2;
    put16(buf + p, 0x0017); p += 2;
    put16(buf + p, 0x0018); p += 2;

    put16(buf + p, 0x000b); p += 2; put16(buf + p, 2); p += 2;
    buf[p++] = 1; buf[p++] = 0;

    static const uint16_t sa[] = { 0x0403,0x0804,0x0401,0x0503,0x0805,0x0501,0x0806,0x0601,0x0201 };
    uint32_t sn = sizeof(sa) / sizeof(sa[0]);
    put16(buf + p, 0x000d); p += 2; put16(buf + p, (uint16_t)(2 + 2*sn)); p += 2;
    put16(buf + p, (uint16_t)(2*sn)); p += 2;
    for (uint32_t i = 0; i < sn; i++) { put16(buf + p, sa[i]); p += 2; }

    put16(buf + p, 0xff01); p += 2; put16(buf + p, 1); p += 2; buf[p++] = 0;

    put16(buf + p, 0x002b); p += 2; put16(buf + p, 5); p += 2;
    buf[p++] = 4;
    put16(buf + p, 0x0304); p += 2;
    put16(buf + p, 0x0303); p += 2;

    put16(buf + p, 0x0033); p += 2; put16(buf + p, 2 + 36 + 69); p += 2;
    put16(buf + p, 36 + 69); p += 2;
    put16(buf + p, 0x001d); p += 2;
    put16(buf + p, 32); p += 2;
    memcpy(buf + p, c->kx_pub, 32); p += 32;
    put16(buf + p, 0x0017); p += 2;
    put16(buf + p, 65); p += 2;
    memcpy(buf + p, c->ec_pub, 65); p += 65;

    put16(buf + ext_len_at, (uint16_t)(p - ext0));
    return p;
}

#include "x509.h"

static int tls13_finish(struct tls_conn *c, const char *sni, uint64_t t_end,
                        const uint8_t shared[32]) {
    int h384 = c->sha384;
    uint32_t H = h384 ? 48 : 32;
    uint8_t zeros[48]; memset(zeros, 0, sizeof zeros);

    uint8_t eh[48]; hash_of(h384, (const uint8_t *)"", 0, eh);
    uint8_t early[48];   hkdf_extract(h384, zeros, H, zeros, H, early);
    uint8_t derived[48]; derive_secret(h384, early, "derived", eh, H, derived);
    uint8_t hs[48];      hkdf_extract(h384, derived, H, shared, 32, hs);

    uint8_t th[48]; uint32_t thl = transcript_digest(c, th);
    derive_secret(h384, hs, "c hs traffic", th, thl, c->hs_c_secret);
    derive_secret(h384, hs, "s hs traffic", th, thl, c->hs_s_secret);

    uint8_t derived2[48]; derive_secret(h384, hs, "derived", eh, H, derived2);
    hkdf_extract(h384, derived2, H, zeros, H, c->ms13);

    traffic_keyiv(h384, c->hs_c_secret, c->key_len, c->cw_key, c->c_iv);
    traffic_keyiv(h384, c->hs_s_secret, c->key_len, c->sw_key, c->s_iv);
    c->rx_secure = 1; c->rseq = 0;
    c->tx_secure = 1; c->wseq = 0;

    c->hs_len = c->hs_off = 0;
    int got_fin = 0, cert_ok = 0, cv_ok = 0;
    uint8_t leaf_spki[1200]; uint32_t leaf_spki_len = 0;
    while (!got_fin) {
        if (c->hs_len - c->hs_off >= 4) {
            uint8_t *m = c->hs + c->hs_off;
            uint32_t ml = ((uint32_t)m[1] << 16) | ((uint32_t)m[2] << 8) | m[3];
            if (c->hs_len - c->hs_off >= 4 + ml) {
                uint8_t mt = m[0]; uint8_t *body = m + 4;
                if (mt == HS_FINISHED) {
                    uint8_t tf[48]; uint32_t tfl = transcript_digest(c, tf);
                    uint8_t fk[48]; expand_label(h384, c->hs_s_secret, "finished", 0, 0, fk, H);
                    uint8_t exp[48]; hmac_h(h384, fk, H, tf, tfl, exp);
                    if (ml != H || memcmp(exp, body, H) != 0) {
                        DBG("tls13: server Finished mismatch\n"); return -1;
                    }
                    transcript_add(c, body, ml);
                    got_fin = 1;
                } else if (mt == HS_CERTIFICATE) {
                    if (tls_verify_chain(body, ml, sni, leaf_spki, &leaf_spki_len,
                                         sizeof leaf_spki) == 0) cert_ok = 1;
                    else { DBG("tls13: cert chain rejected\n"); return -1; }
                    transcript_add(c, body, ml);
                } else if (mt == HS_CERT_VERIFY) {
                    if (ml < 4 || !cert_ok) { DBG("tls13: stray CertVerify\n"); return -1; }
                    uint16_t sigalg = ((uint16_t)body[0] << 8) | body[1];
                    uint16_t siglen = ((uint16_t)body[2] << 8) | body[3];
                    if (4u + siglen > ml) return -1;
                    uint8_t th[48]; uint32_t thl = transcript_digest(c, th);
                    static const char ctxs[] = "TLS 1.3, server CertificateVerify";
                    uint8_t content[64 + sizeof ctxs + 48]; uint32_t cl = 0;
                    memset(content, 0x20, 64); cl = 64;
                    memcpy(content + cl, ctxs, sizeof ctxs - 1); cl += sizeof ctxs - 1;
                    content[cl++] = 0x00;
                    memcpy(content + cl, th, thl); cl += thl;
                    if (x509_verify_certverify(leaf_spki, leaf_spki_len, sigalg,
                                               content, cl, body + 4, siglen) != 0) {
                        DBG("tls13: CertificateVerify failed\n"); return -1;
                    }
                    cv_ok = 1;
                    transcript_add(c, body, ml);
                } else {
                    transcript_add(c, body, ml);
                }
                c->hs_off += 4 + ml;
                continue;
            }
        }
        if (c->hs_off) { memmove(c->hs, c->hs + c->hs_off, c->hs_len - c->hs_off);
                         c->hs_len -= c->hs_off; c->hs_off = 0; }
        uint64_t now = pit_ticks();
        if (now >= t_end) { DBG("tls13: flight deadline\n"); return -1; }
        uint8_t t; uint32_t rl;
        int r = record_read(c, &t, c->rec, &rl, (uint32_t)(t_end - now));
        if (r <= 0) { DBG("tls13: flight read=%d\n", r); return -1; }
        if (t == REC_CCS) continue;
        if (t == REC_ALERT) { DBG("tls13: alert in flight\n"); return -1; }
        if (t != REC_HS) continue;
        if (c->hs_len + rl > HSBUF) return -1;
        memcpy(c->hs + c->hs_len, c->rec, rl);
        c->hs_len += rl;
    }
    if (!cert_ok || !cv_ok) { DBG("tls13: missing Certificate/CertificateVerify\n"); return -1; }

    uint8_t ts[48]; uint32_t tsl = transcript_digest(c, ts);
    uint8_t c_ap[48], s_ap[48];
    derive_secret(h384, c->ms13, "c ap traffic", ts, tsl, c_ap);
    derive_secret(h384, c->ms13, "s ap traffic", ts, tsl, s_ap);

    uint8_t fk[48]; expand_label(h384, c->hs_c_secret, "finished", 0, 0, fk, H);
    uint8_t vd[48]; hmac_h(h384, fk, H, ts, tsl, vd);
    uint8_t fin[4 + 48];
    fin[0] = HS_FINISHED; fin[1] = 0; put16(fin + 2, (uint16_t)H);
    memcpy(fin + 4, vd, H);
    if (record_send_enc(c, REC_HS, fin, 4 + H) < 0) return -1;

    traffic_keyiv(h384, c_ap, c->key_len, c->cw_key, c->c_iv);
    traffic_keyiv(h384, s_ap, c->key_len, c->sw_key, c->s_iv);
    c->wseq = 0; c->rseq = 0;

    c->established = 1;
    DBG("tls13: handshake ok (keylen=%d sha384=%d)\n", c->key_len, c->sha384);
    return 0;
}

static int do_handshake(struct tls_conn *c, const char *sni, uint32_t timeout) {
    uint8_t msg[800];

    sha256_init(&c->hs_hash);
    sha384_init(&c->hs_hash384);
    rng_bytes(c->client_random, 32);
    rng_bytes(c->legacy_sid, 32);

    rng_bytes(c->kx_priv, 32);
    x25519(c->kx_pub, c->kx_priv, x25519_basepoint);
    rng_bytes(c->ec_priv, 32);
    p256_clamp_priv(c->ec_priv);
    p256_pub_from_priv(c->ec_priv, c->ec_pub);

    uint32_t blen = build_client_hello(c, sni, msg + 4);
    msg[0] = HS_CLIENT_HELLO; msg[1] = 0; put16(msg + 2, (uint16_t)blen);
    transcript_add(c, msg + 4, blen);
    if (record_send_plain(c, REC_HS, 1, msg, 4 + blen) < 0) return -1;

    uint64_t t_end = pit_ticks() + timeout;

    uint8_t server_pub[65]; int have_pub = 0, got_sh = 0, done = 0;
    int kx_curve = 0;
    uint8_t ec_priv[32];
    uint8_t ec_pub[65];
    while (!done) {
        uint64_t now = pit_ticks();
        if (now >= t_end) { DBG("tls: handshake deadline\n"); return -1; }
        uint8_t mt; uint8_t *b; uint32_t bl;
        int r = hs_next(c, &mt, &b, &bl, (uint32_t)(t_end - now));
        if (r != 1) { DBG("tls: hs_next=%d\n", r); return -1; }
        transcript_add(c, b, bl);
        switch (mt) {
        case HS_SERVER_HELLO: {
            if (bl < 38) return -1;
            memcpy(c->server_random, b + 2, 32);
            uint32_t o = 34; uint8_t sid = b[o++]; o += sid;
            if (o + 3 > bl) return -1;
            uint16_t suite = ((uint16_t)b[o] << 8) | b[o+1]; o += 2;
            o += 1;
            if      (suite == 0xC02B || suite == 0xC02F || suite == 0x1301) { c->key_len = 16; c->sha384 = 0; }
            else if (suite == 0xC02C || suite == 0xC030 || suite == 0x1302) { c->key_len = 32; c->sha384 = 1; }
            else { DBG("tls: bad suite %x\n", suite); return -1; }

            uint8_t sv_pub[65]; int have_sv_pub = 0, is13 = 0;
            if (o + 2 <= bl) {
                uint32_t et = ((uint32_t)b[o] << 8) | b[o+1]; o += 2;
                uint32_t eend = o + et; if (eend > bl) eend = bl;
                while (o + 4 <= eend) {
                    uint16_t xt = ((uint16_t)b[o]   << 8) | b[o+1];
                    uint16_t xl = ((uint16_t)b[o+2] << 8) | b[o+3];
                    o += 4; if (o + xl > eend) break;
                    if (xt == 0x002b && xl >= 2) {
                        if ((((uint16_t)b[o] << 8) | b[o+1]) == 0x0304) is13 = 1;
                    } else if (xt == 0x0033 && xl >= 4) {
                        uint16_t grp = ((uint16_t)b[o]   << 8) | b[o+1];
                        uint16_t kl  = ((uint16_t)b[o+2] << 8) | b[o+3];
                        if (grp == 0x001d && kl == 32 && xl >= 4 + 32) {
                            memcpy(sv_pub, b + o + 4, 32); have_sv_pub = 1;
                        } else if (grp == 0x0017 && kl == 65 && xl >= 4 + 65 && b[o + 4] == 4) {
                            memcpy(sv_pub, b + o + 4, 65); have_sv_pub = 2;
                        }
                    }
                    o += xl;
                }
            }
            DBG("tls: suite=%x keylen=%d sha384=%d tls13=%d\n", suite, c->key_len, c->sha384, is13);
            got_sh = 1;
            if (is13) {
                if (!have_sv_pub) { DBG("tls13: no key_share we offered\n"); return -1; }
                c->tls13 = 1;
                uint8_t shared[32];
                if (have_sv_pub == 2) { if (p256_ecdh(shared, c->ec_priv, sv_pub) != 0) return -1; }
                else x25519(shared, c->kx_priv, sv_pub);
                return tls13_finish(c, sni, t_end, shared);
            }
            if (suite == 0x1301 || suite == 0x1302) { DBG("tls: 1.3 suite, no 1.3\n"); return -1; }
            break;
        }
        case HS_CERTIFICATE:
            break;
        case HS_SKE: {
            if (bl < 4) return -1;
            if (b[0] != 3) return -1;
            uint16_t curve = ((uint16_t)b[1] << 8) | b[2];
            uint8_t pl = b[3];
            if (4u + pl > bl) return -1;
            if (curve == 0x001d) {
                if (pl != 32) return -1;
                memcpy(server_pub, b + 4, 32); kx_curve = 0;
            } else if (curve == 0x0017) {
                if (pl != 65 || b[4] != 0x04) return -1;
                memcpy(server_pub, b + 4, 65); kx_curve = 1;
            } else { DBG("tls: curve %x unsupported\n", curve); return -1; }
            have_pub = 1;
            break;
        }
        case HS_CERT_REQ:
            break;
        case HS_SHD:
            done = 1;
            break;
        default:
            break;
        }
    }
    if (!got_sh || !have_pub) return -1;

    uint8_t pms[32];
    if (kx_curve == 1) {
        rng_bytes(ec_priv, 32);
        p256_clamp_priv(ec_priv);
        p256_pub_from_priv(ec_priv, ec_pub);
        if (p256_ecdh(pms, ec_priv, server_pub) != 0) { DBG("tls: p256 ecdh failed\n"); return -1; }
    } else {
        x25519(pms, c->kx_priv, server_pub);
    }

    uint8_t seed[64];
    memcpy(seed, c->client_random, 32); memcpy(seed + 32, c->server_random, 32);
    prf_h(c->sha384, pms, 32, "master secret", seed, 64, c->master, 48);

    memcpy(seed, c->server_random, 32); memcpy(seed + 32, c->client_random, 32);
    uint32_t kl = c->key_len;
    uint8_t kb[2*32 + 8];
    prf_h(c->sha384, c->master, 48, "key expansion", seed, 64, kb, 2*kl + 8);
    memcpy(c->cw_key, kb,           kl);
    memcpy(c->sw_key, kb + kl,      kl);
    memcpy(c->cw_iv,  kb + 2*kl,    4);
    memcpy(c->sw_iv,  kb + 2*kl + 4, 4);

    if (kx_curve == 1) {
        msg[0] = HS_CKE; msg[1] = 0; put16(msg + 2, 66);
        msg[4] = 65; memcpy(msg + 5, ec_pub, 65);
        transcript_add(c, msg + 4, 66);
        if (record_send_plain(c, REC_HS, 3, msg, 4 + 66) < 0) return -1;
    } else {
        msg[0] = HS_CKE; msg[1] = 0; put16(msg + 2, 33);
        msg[4] = 32; memcpy(msg + 5, c->kx_pub, 32);
        transcript_add(c, msg + 4, 33);
        if (record_send_plain(c, REC_HS, 3, msg, 4 + 33) < 0) return -1;
    }

    uint8_t one = 1;
    if (record_send_plain(c, REC_CCS, 3, &one, 1) < 0) return -1;
    c->tx_secure = 1; c->wseq = 0;

    uint8_t th[48]; uint32_t thl = transcript_digest(c, th);
    uint8_t vd[12];
    prf_h(c->sha384, c->master, 48, "client finished", th, thl, vd, 12);
    msg[0] = HS_FINISHED; msg[1] = 0; put16(msg + 2, 12);
    memcpy(msg + 4, vd, 12);
    transcript_add(c, msg + 4, 12);
    if (record_send(c, REC_HS, msg, 4 + 12) < 0) return -1;

    int got_fin = 0;
    while (!got_fin) {
        uint64_t now = pit_ticks();
        if (now >= t_end) { DBG("tls: handshake deadline (flight2)\n"); return -1; }
        uint8_t t; uint32_t rl;
        int r = record_read(c, &t, c->rec, &rl, (uint32_t)(t_end - now));
        if (r != 1) { DBG("tls: flight2 read=%d\n", r); return -1; }
        if (t == REC_CCS) { c->rx_secure = 1; c->rseq = 0; continue; }
        if (t == REC_ALERT) { DBG("tls: server alert\n"); return -1; }
        if (t != REC_HS) continue;
        uint32_t o = 0;
        while (o + 4 <= rl) {
            uint8_t mt = c->rec[o];
            uint32_t ml = ((uint32_t)c->rec[o+1] << 16) | ((uint32_t)c->rec[o+2] << 8) | c->rec[o+3];
            if (o + 4 + ml > rl) break;
            uint8_t *b = c->rec + o + 4;
            if (mt == HS_NEW_TICKET) {
                transcript_add(c, b, ml);
            } else if (mt == HS_FINISHED) {
                uint8_t exp[12]; uint8_t h2[48]; uint32_t h2l = transcript_digest(c, h2);
                prf_h(c->sha384, c->master, 48, "server finished", h2, h2l, exp, 12);
                if (ml != 12 || memcmp(exp, b, 12) != 0) { DBG("tls: server Finished mismatch\n"); return -1; }
                got_fin = 1;
                break;
            }
            o += 4 + ml;
        }
    }

    DBG("tls: handshake ok (keylen=%d sha384=%d)\n", c->key_len, c->sha384);
    c->established = 1;
    return 0;
}

struct tls_conn *tls_connect(uint32_t dst_ip, uint16_t port,
                             const char *sni, uint32_t timeout_ms) {
    netaddr dst = netaddr_v4(dst_ip);
    return tls_connect_addr(&dst, port, sni, timeout_ms);
}

struct tls_conn *tls_connect_addr(const netaddr *dst, uint16_t port,
                                  const char *sni, uint32_t timeout_ms) {
    rng_mix();
    struct tls_conn *c = (struct tls_conn *)kmalloc(sizeof(*c));
    if (!c) return 0;
    memset(c, 0, sizeof(*c));

    c->tcp = tcp_connect_addr(dst, port, timeout_ms);
    if (!c->tcp) { kfree(c); return 0; }

    if (do_handshake(c, sni, timeout_ms ? timeout_ms : 8000) != 0) {
        tcp_close(c->tcp);
        kfree(c);
        return 0;
    }
    return c;
}

int tls_send(struct tls_conn *c, const void *data, uint32_t len) {
    if (!c || !c->established) return -1;
    const uint8_t *p = (const uint8_t *)data;
    uint32_t off = 0;
    while (off < len) {
        uint32_t chunk = len - off; if (chunk > 16384) chunk = 16384;
        if (record_send(c, REC_APP, p + off, chunk) < 0) return -1;
        off += chunk;
    }
    return (int)len;
}

int tls_recv(struct tls_conn *c, void *buf, uint32_t cap, uint32_t timeout_ms) {
    if (!c || !c->established) return -1;
    if (c->app_off >= c->app_len) {
        for (;;) {
            uint8_t t; uint32_t rl;
            int r = record_read(c, &t, c->rec, &rl, timeout_ms);
            if (r <= 0) return r;
            if (t == REC_APP)   { c->app_off = 0; c->app_len = rl; break; }
            if (t == REC_ALERT) return 0;
            if (t == REC_HS)    continue;
        }
    }
    uint32_t n = c->app_len - c->app_off;
    if (n > cap) n = cap;
    memcpy(buf, c->rec + c->app_off, n);
    c->app_off += n;
    return (int)n;
}

void tls_close(struct tls_conn *c) {
    if (!c) return;
    if (c->established && c->tx_secure) {
        uint8_t alert[2] = { 1, 0 };
        record_send(c, REC_ALERT, alert, 2);
    }
    if (c->tcp) tcp_close(c->tcp);
    kfree(c);
}

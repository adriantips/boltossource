// RFC 8032 section 7.1 vectors, plus a tampered message that must fail.
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include "crypto.h"
#include "string.h"

static int fails;

static void hex(const char *h, uint8_t *o, int n) {
    for (int i = 0; i < n; i++) { char b[3] = { h[2*i], h[2*i+1], 0 }; o[i] = (uint8_t)strtoul(b, 0, 16); }
}

static void one(const char *name, const char *sk, const char *pk, const char *msg, const char *sig) {
    uint8_t seed[32], pub[32], want_pub[32], m[1024], s[64], want_sig[64];
    int mlen = (int)strlen(msg) / 2;
    hex(sk, seed, 32); hex(pk, want_pub, 32); hex(msg, m, mlen); hex(sig, want_sig, 64);
    ed25519_pub_from_seed(seed, pub);
    if (memcmp(pub, want_pub, 32)) { printf("  FAIL %s public key\n", name); fails++; }
    ed25519_sign(seed, pub, m, (uint32_t)mlen, s);
    if (memcmp(s, want_sig, 64)) { printf("  FAIL %s signature\n", name); fails++; }
    if (ed25519_verify(pub, m, (uint32_t)mlen, s)) { printf("  FAIL %s verify\n", name); fails++; }
    s[5] ^= 1;
    if (!ed25519_verify(pub, m, (uint32_t)mlen, s)) { printf("  FAIL %s accepted a bad signature\n", name); fails++; }
}

int main(void) {
    one("test1",
        "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60",
        "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a",
        "",
        "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b");
    one("test2",
        "4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb",
        "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c",
        "72",
        "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00");
    one("test3",
        "c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7",
        "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025",
        "af82",
        "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a");
    printf(fails ? "ed25519: %d failures\n" : "ed25519: RFC 8032 vectors pass\n", fails);
    return fails != 0;
}

/*
 * insignia_crypto.h -- SHA-1, HMAC-SHA1 and 3DES-CBC decryption for the
 * Linux Setup Insignia (insignia_setup_linux.c), where the Windows one uses
 * BCrypt. Plain C, no library: SHA-1 per FIPS 180-1, HMAC per RFC 2104,
 * DES per FIPS 46-3 (3DES EDE, three keys, as BCrypt's 24-byte key).
 * Speed does not matter here: a few kilobytes are hashed per check.
 */
#ifndef INSIGNIA_CRYPTO_H
#define INSIGNIA_CRYPTO_H
#include <stdint.h>
#include <string.h>

/* ---- SHA-1 ---------------------------------------------------------------------------------- */
typedef struct { uint32_t h[5]; uint64_t len; uint8_t buf[64]; unsigned n; } IcSha1;

static uint32_t ic_rol(uint32_t v, int b) { return (v << b) | (v >> (32 - b)); }

static void ic_sha1_block(IcSha1 *c, const uint8_t *p)
{
    uint32_t w[80], a = c->h[0], b = c->h[1], d = c->h[2], e = c->h[3], f = c->h[4], t;
    int i;
    for (i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (i = 16; i < 80; i++) w[i] = ic_rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    for (i = 0; i < 80; i++) {
        uint32_t k, fn;
        if (i < 20)      { fn = (b & d) | (~b & e);          k = 0x5A827999u; }
        else if (i < 40) { fn = b ^ d ^ e;                   k = 0x6ED9EBA1u; }
        else if (i < 60) { fn = (b & d) | (b & e) | (d & e); k = 0x8F1BBCDCu; }
        else             { fn = b ^ d ^ e;                   k = 0xCA62C1D6u; }
        t = ic_rol(a, 5) + fn + f + k + w[i];
        f = e; e = d; d = ic_rol(b, 30); b = a; a = t;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += d; c->h[3] += e; c->h[4] += f;
    memset(w, 0, sizeof w);
}

static void ic_sha1_init(IcSha1 *c)
{
    static const uint32_t iv[5] = { 0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u };
    memcpy(c->h, iv, sizeof iv);
    c->len = 0;
    c->n = 0;
}

static void ic_sha1_update(IcSha1 *c, const uint8_t *d, size_t n)
{
    c->len += n;
    while (n) {
        unsigned k = 64 - c->n;
        if (k > n) k = (unsigned)n;
        memcpy(c->buf + c->n, d, k);
        c->n += k; d += k; n -= k;
        if (c->n == 64) { ic_sha1_block(c, c->buf); c->n = 0; }
    }
}

static void ic_sha1_final(IcSha1 *c, uint8_t out[20])
{
    uint64_t bits = c->len * 8;
    uint8_t pad = 0x80, z = 0, l[8];
    int i;
    ic_sha1_update(c, &pad, 1);
    while (c->n != 56) ic_sha1_update(c, &z, 1);
    for (i = 0; i < 8; i++) l[i] = (uint8_t)(bits >> (56 - 8 * i));
    ic_sha1_update(c, l, 8);
    for (i = 0; i < 20; i++) out[i] = (uint8_t)(c->h[i / 4] >> (24 - 8 * (i % 4)));
    memset(c, 0, sizeof *c);
}

static int ic_sha1(const uint8_t *d, size_t n, uint8_t out[20])
{
    IcSha1 c;
    ic_sha1_init(&c);
    ic_sha1_update(&c, d, n);
    ic_sha1_final(&c, out);
    return 1;
}

static int ic_hmac_sha1(const uint8_t *key, size_t kl, const uint8_t *d, size_t n, uint8_t out[20])
{
    uint8_t k[64], pad[64], inner[20];
    IcSha1 c;
    int i;
    memset(k, 0, sizeof k);
    if (kl > 64) ic_sha1(key, kl, k); else memcpy(k, key, kl);
    for (i = 0; i < 64; i++) pad[i] = (uint8_t)(k[i] ^ 0x36);
    ic_sha1_init(&c); ic_sha1_update(&c, pad, 64); ic_sha1_update(&c, d, n); ic_sha1_final(&c, inner);
    for (i = 0; i < 64; i++) pad[i] = (uint8_t)(k[i] ^ 0x5C);
    ic_sha1_init(&c); ic_sha1_update(&c, pad, 64); ic_sha1_update(&c, inner, 20); ic_sha1_final(&c, out);
    memset(k, 0, sizeof k); memset(pad, 0, sizeof pad); memset(inner, 0, sizeof inner);
    return 1;
}

/* ---- DES / 3DES-CBC ------------------------------------------------------------------------- */
static const uint8_t ic_des_ip[64] = { 58,50,42,34,26,18,10,2,60,52,44,36,28,20,12,4,62,54,46,38,30,22,14,6,
    64,56,48,40,32,24,16,8,57,49,41,33,25,17,9,1,59,51,43,35,27,19,11,3,61,53,45,37,29,21,13,5,63,55,47,39,31,23,15,7 };
static const uint8_t ic_des_fp[64] = { 40,8,48,16,56,24,64,32,39,7,47,15,55,23,63,31,38,6,46,14,54,22,62,30,
    37,5,45,13,53,21,61,29,36,4,44,12,52,20,60,28,35,3,43,11,51,19,59,27,34,2,42,10,50,18,58,26,33,1,41,9,49,17,57,25 };
static const uint8_t ic_des_e[48] = { 32,1,2,3,4,5,4,5,6,7,8,9,8,9,10,11,12,13,12,13,14,15,16,17,
    16,17,18,19,20,21,20,21,22,23,24,25,24,25,26,27,28,29,28,29,30,31,32,1 };
static const uint8_t ic_des_p[32] = { 16,7,20,21,29,12,28,17,1,15,23,26,5,18,31,10,2,8,24,14,32,27,3,9,19,13,30,6,22,11,4,25 };
static const uint8_t ic_des_pc1[56] = { 57,49,41,33,25,17,9,1,58,50,42,34,26,18,10,2,59,51,43,35,27,19,11,3,60,52,44,36,
    63,55,47,39,31,23,15,7,62,54,46,38,30,22,14,6,61,53,45,37,29,21,13,5,28,20,12,4 };
static const uint8_t ic_des_pc2[48] = { 14,17,11,24,1,5,3,28,15,6,21,10,23,19,12,4,26,8,16,7,27,20,13,2,
    41,52,31,37,47,55,30,40,51,45,33,48,44,49,39,56,34,53,46,42,50,36,29,32 };
static const uint8_t ic_des_rot[16] = { 1,1,2,2,2,2,2,2,1,2,2,2,2,2,2,1 };
static const uint8_t ic_des_s[8][64] = {
    { 14,4,13,1,2,15,11,8,3,10,6,12,5,9,0,7, 0,15,7,4,14,2,13,1,10,6,12,11,9,5,3,8,
      4,1,14,8,13,6,2,11,15,12,9,7,3,10,5,0, 15,12,8,2,4,9,1,7,5,11,3,14,10,0,6,13 },
    { 15,1,8,14,6,11,3,4,9,7,2,13,12,0,5,10, 3,13,4,7,15,2,8,14,12,0,1,10,6,9,11,5,
      0,14,7,11,10,4,13,1,5,8,12,6,9,3,2,15, 13,8,10,1,3,15,4,2,11,6,7,12,0,5,14,9 },
    { 10,0,9,14,6,3,15,5,1,13,12,7,11,4,2,8, 13,7,0,9,3,4,6,10,2,8,5,14,12,11,15,1,
      13,6,4,9,8,15,3,0,11,1,2,12,5,10,14,7, 1,10,13,0,6,9,8,7,4,15,14,3,11,5,2,12 },
    { 7,13,14,3,0,6,9,10,1,2,8,5,11,12,4,15, 13,8,11,5,6,15,0,3,4,7,2,12,1,10,14,9,
      10,6,9,0,12,11,7,13,15,1,3,14,5,2,8,4, 3,15,0,6,10,1,13,8,9,4,5,11,12,7,2,14 },
    { 2,12,4,1,7,10,11,6,8,5,3,15,13,0,14,9, 14,11,2,12,4,7,13,1,5,0,15,10,3,9,8,6,
      4,2,1,11,10,13,7,8,15,9,12,5,6,3,0,14, 11,8,12,7,1,14,2,13,6,15,0,9,10,4,5,3 },
    { 12,1,10,15,9,2,6,8,0,13,3,4,14,7,5,11, 10,15,4,2,7,12,9,5,6,1,13,14,0,11,3,8,
      9,14,15,5,2,8,12,3,7,0,4,10,1,13,11,6, 4,3,2,12,9,5,15,10,11,14,1,7,6,0,8,13 },
    { 4,11,2,14,15,0,8,13,3,12,9,7,5,10,6,1, 13,0,11,7,4,9,1,10,14,3,5,12,2,15,8,6,
      1,4,11,13,12,3,7,14,10,15,6,8,0,5,9,2, 6,11,13,8,1,4,10,7,9,5,0,15,14,2,3,12 },
    { 13,2,8,4,6,15,11,1,10,9,3,14,5,0,12,7, 1,15,13,8,10,3,7,4,12,5,6,11,0,14,9,2,
      7,11,4,1,9,12,14,2,0,6,10,13,15,3,5,8, 2,1,14,7,4,10,8,13,15,12,9,0,3,5,6,11 } };

/* Bits of v (inbits wide, bit 1 = the most significant) picked by tab. */
static uint64_t ic_perm(uint64_t v, const uint8_t *tab, int n, int inbits)
{
    uint64_t o = 0;
    int i;
    for (i = 0; i < n; i++) o = o << 1 | ((v >> (inbits - tab[i])) & 1);
    return o;
}

static void ic_des_keys(const uint8_t key[8], uint64_t sub[16])
{
    uint64_t k = 0, cd;
    uint32_t c, d;
    int i;
    for (i = 0; i < 8; i++) k = k << 8 | key[i];
    cd = ic_perm(k, ic_des_pc1, 56, 64);
    c = (uint32_t)(cd >> 28) & 0xFFFFFFFu; d = (uint32_t)cd & 0xFFFFFFFu;
    for (i = 0; i < 16; i++) {
        int r = ic_des_rot[i];
        c = ((c << r) | (c >> (28 - r))) & 0xFFFFFFFu;
        d = ((d << r) | (d >> (28 - r))) & 0xFFFFFFFu;
        sub[i] = ic_perm((uint64_t)c << 28 | d, ic_des_pc2, 48, 56);
    }
}

static uint64_t ic_des_block(uint64_t in, const uint64_t sub[16], int decrypt)
{
    uint64_t x = ic_perm(in, ic_des_ip, 64, 64);
    uint32_t l = (uint32_t)(x >> 32), r = (uint32_t)x, t;
    int i, j;
    for (i = 0; i < 16; i++) {
        uint64_t e = ic_perm(r, ic_des_e, 48, 32) ^ sub[decrypt ? 15 - i : i];
        uint32_t s = 0;
        for (j = 0; j < 8; j++) {
            unsigned six = (unsigned)(e >> (42 - 6 * j)) & 63;
            s = s << 4 | ic_des_s[j][((six & 32) >> 4 | (six & 1)) * 16 + ((six >> 1) & 15)];
        }
        t = l ^ (uint32_t)ic_perm(s, ic_des_p, 32, 32);
        l = r; r = t;
    }
    return ic_perm((uint64_t)r << 32 | l, ic_des_fp, 64, 64);
}

/* 3DES EDE (k1, k2, k3) in CBC, decrypting n bytes (a multiple of 8) in place. */
static int ic_des3_cbc_decrypt(const uint8_t key[24], const uint8_t iv_in[8], uint8_t *d, size_t n)
{
    uint64_t k1[16], k2[16], k3[16], iv = 0, c, p;
    size_t o;
    int i;
    if (n % 8) return 0;
    ic_des_keys(key, k1); ic_des_keys(key + 8, k2); ic_des_keys(key + 16, k3);
    for (i = 0; i < 8; i++) iv = iv << 8 | iv_in[i];
    for (o = 0; o < n; o += 8) {
        c = 0;
        for (i = 0; i < 8; i++) c = c << 8 | d[o + i];
        p = ic_des_block(ic_des_block(ic_des_block(c, k3, 1), k2, 0), k1, 1) ^ iv;
        iv = c;
        for (i = 0; i < 8; i++) d[o + i] = (uint8_t)(p >> (56 - 8 * i));
    }
    memset(k1, 0, sizeof k1); memset(k2, 0, sizeof k2); memset(k3, 0, sizeof k3);
    return 1;
}

#endif

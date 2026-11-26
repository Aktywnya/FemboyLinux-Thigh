/* SHA-256 backend for XZ Embedded's SHA-256 Check field.
   Same in-house algorithm as sha256.c - no libcrypto, no external tools.
   Needed for release tarballs such as xz-5.6.4.tar.xz (Check = SHA-256). */
#include "xz_private.h"

#ifdef XZ_USE_SHA256

static const uint32_t K[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
};

static uint32_t rotr32(uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }

static void sha_block(struct xz_sha256 *s, const uint8_t *p)
{
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[i*4] << 24) | ((uint32_t)p[i*4+1] << 16)
             | ((uint32_t)p[i*4+2] << 8) | (uint32_t)p[i*4+3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i-15], 7) ^ rotr32(w[i-15], 18) ^ (w[i-15] >> 3);
        uint32_t s1 = rotr32(w[i-2], 17) ^ rotr32(w[i-2], 19) ^ (w[i-2] >> 10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    uint32_t a=s->state[0], b=s->state[1], c=s->state[2], d=s->state[3];
    uint32_t e=s->state[4], f=s->state[5], g=s->state[6], h=s->state[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = rotr32(e,6) ^ rotr32(e,11) ^ rotr32(e,25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + K[i] + w[i];
        uint32_t S0 = rotr32(a,2) ^ rotr32(a,13) ^ rotr32(a,22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    s->state[0]+=a; s->state[1]+=b; s->state[2]+=c; s->state[3]+=d;
    s->state[4]+=e; s->state[5]+=f; s->state[6]+=g; s->state[7]+=h;
}

XZ_EXTERN void xz_sha256_reset(struct xz_sha256 *s)
{
    s->state[0]=0x6a09e667; s->state[1]=0xbb67ae85;
    s->state[2]=0x3c6ef372; s->state[3]=0xa54ff53a;
    s->state[4]=0x510e527f; s->state[5]=0x9b05688c;
    s->state[6]=0x1f83d9ab; s->state[7]=0x5be0cd19;
    s->size = 0;
    memzero(s->data, sizeof(s->data));
}

XZ_EXTERN void xz_sha256_update(const uint8_t *buf, size_t size,
                                struct xz_sha256 *s)
{
    /* Bytes still free in the current (incomplete) block, from the OLD
       total. Updating s->size first would point at the wrong offset. */
    size_t left = 64 - (size_t)(s->size & 63);
    s->size += size;

    if (size < left) {
        memcpy(s->data + (64 - left), buf, size);
        return;
    }
    memcpy(s->data + (64 - left), buf, left);
    buf += left;
    size -= left;
    sha_block(s, s->data);

    while (size >= 64) {
        sha_block(s, buf);
        buf += 64;
        size -= 64;
    }
    if (size) memcpy(s->data, buf, size);
}

XZ_EXTERN bool xz_sha256_validate(const uint8_t *buf, struct xz_sha256 *s)
{
    uint64_t bits = s->size * 8;
    size_t used = (size_t)(s->size & 63);
    /* 55-used zero bytes for a single block, 119-used for two blocks. */
    size_t pad = used < 56 ? 55 - used : 119 - used;
    uint8_t tail[128];
    size_t n = 0;
    tail[n++] = 0x80;
    memset(tail + n, 0, pad);
    n += pad;
    for (int i = 0; i < 8; i++) tail[n++] = (uint8_t)(bits >> (56 - 8*i));
    xz_sha256_update(tail, n, s);

    for (int i = 0; i < 8; i++) {
        uint32_t want = ((uint32_t)buf[i*4] << 24) | ((uint32_t)buf[i*4+1] << 16)
                      | ((uint32_t)buf[i*4+2] << 8) | (uint32_t)buf[i*4+3];
        if (s->state[i] != want) return false;
    }
    return true;
}

#endif

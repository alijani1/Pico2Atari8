// Compact MD5 implementation — RFC 1321 reference algorithm.
// Single-shot md5_hash() plus a streaming init/update/final API.
#include "md5.h"
#include <string.h>

// F, G, H, I as defined in RFC 1321
#define F(x,y,z) (((x) & (y)) | ((~(x)) & (z)))
#define G(x,y,z) (((x) & (z)) | ((y) & (~(z))))
#define H(x,y,z) ((x) ^ (y) ^ (z))
#define I(x,y,z) ((y) ^ ((x) | (~(z))))

#define ROTL32(x,n) (((x) << (n)) | ((x) >> (32 - (n))))

#define STEP(f, a, b, c, d, x, t, s) \
    (a) += f((b),(c),(d)) + (x) + (t); \
    (a) = ROTL32((a), (s));            \
    (a) += (b);

static void md5_transform(uint32_t state[4], const uint8_t block[64]) {
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t x[16];
    for (int i = 0; i < 16; i++) {
        x[i] = ((uint32_t)block[i*4])       |
               ((uint32_t)block[i*4+1] << 8) |
               ((uint32_t)block[i*4+2] << 16)|
               ((uint32_t)block[i*4+3] << 24);
    }

    // Round 1
    STEP(F, a, b, c, d, x[ 0], 0xd76aa478,  7);
    STEP(F, d, a, b, c, x[ 1], 0xe8c7b756, 12);
    STEP(F, c, d, a, b, x[ 2], 0x242070db, 17);
    STEP(F, b, c, d, a, x[ 3], 0xc1bdceee, 22);
    STEP(F, a, b, c, d, x[ 4], 0xf57c0faf,  7);
    STEP(F, d, a, b, c, x[ 5], 0x4787c62a, 12);
    STEP(F, c, d, a, b, x[ 6], 0xa8304613, 17);
    STEP(F, b, c, d, a, x[ 7], 0xfd469501, 22);
    STEP(F, a, b, c, d, x[ 8], 0x698098d8,  7);
    STEP(F, d, a, b, c, x[ 9], 0x8b44f7af, 12);
    STEP(F, c, d, a, b, x[10], 0xffff5bb1, 17);
    STEP(F, b, c, d, a, x[11], 0x895cd7be, 22);
    STEP(F, a, b, c, d, x[12], 0x6b901122,  7);
    STEP(F, d, a, b, c, x[13], 0xfd987193, 12);
    STEP(F, c, d, a, b, x[14], 0xa679438e, 17);
    STEP(F, b, c, d, a, x[15], 0x49b40821, 22);
    // Round 2
    STEP(G, a, b, c, d, x[ 1], 0xf61e2562,  5);
    STEP(G, d, a, b, c, x[ 6], 0xc040b340,  9);
    STEP(G, c, d, a, b, x[11], 0x265e5a51, 14);
    STEP(G, b, c, d, a, x[ 0], 0xe9b6c7aa, 20);
    STEP(G, a, b, c, d, x[ 5], 0xd62f105d,  5);
    STEP(G, d, a, b, c, x[10], 0x02441453,  9);
    STEP(G, c, d, a, b, x[15], 0xd8a1e681, 14);
    STEP(G, b, c, d, a, x[ 4], 0xe7d3fbc8, 20);
    STEP(G, a, b, c, d, x[ 9], 0x21e1cde6,  5);
    STEP(G, d, a, b, c, x[14], 0xc33707d6,  9);
    STEP(G, c, d, a, b, x[ 3], 0xf4d50d87, 14);
    STEP(G, b, c, d, a, x[ 8], 0x455a14ed, 20);
    STEP(G, a, b, c, d, x[13], 0xa9e3e905,  5);
    STEP(G, d, a, b, c, x[ 2], 0xfcefa3f8,  9);
    STEP(G, c, d, a, b, x[ 7], 0x676f02d9, 14);
    STEP(G, b, c, d, a, x[12], 0x8d2a4c8a, 20);
    // Round 3
    STEP(H, a, b, c, d, x[ 5], 0xfffa3942,  4);
    STEP(H, d, a, b, c, x[ 8], 0x8771f681, 11);
    STEP(H, c, d, a, b, x[11], 0x6d9d6122, 16);
    STEP(H, b, c, d, a, x[14], 0xfde5380c, 23);
    STEP(H, a, b, c, d, x[ 1], 0xa4beea44,  4);
    STEP(H, d, a, b, c, x[ 4], 0x4bdecfa9, 11);
    STEP(H, c, d, a, b, x[ 7], 0xf6bb4b60, 16);
    STEP(H, b, c, d, a, x[10], 0xbebfbc70, 23);
    STEP(H, a, b, c, d, x[13], 0x289b7ec6,  4);
    STEP(H, d, a, b, c, x[ 0], 0xeaa127fa, 11);
    STEP(H, c, d, a, b, x[ 3], 0xd4ef3085, 16);
    STEP(H, b, c, d, a, x[ 6], 0x04881d05, 23);
    STEP(H, a, b, c, d, x[ 9], 0xd9d4d039,  4);
    STEP(H, d, a, b, c, x[12], 0xe6db99e5, 11);
    STEP(H, c, d, a, b, x[15], 0x1fa27cf8, 16);
    STEP(H, b, c, d, a, x[ 2], 0xc4ac5665, 23);
    // Round 4
    STEP(I, a, b, c, d, x[ 0], 0xf4292244,  6);
    STEP(I, d, a, b, c, x[ 7], 0x432aff97, 10);
    STEP(I, c, d, a, b, x[14], 0xab9423a7, 15);
    STEP(I, b, c, d, a, x[ 5], 0xfc93a039, 21);
    STEP(I, a, b, c, d, x[12], 0x655b59c3,  6);
    STEP(I, d, a, b, c, x[ 3], 0x8f0ccc92, 10);
    STEP(I, c, d, a, b, x[10], 0xffeff47d, 15);
    STEP(I, b, c, d, a, x[ 1], 0x85845dd1, 21);
    STEP(I, a, b, c, d, x[ 8], 0x6fa87e4f,  6);
    STEP(I, d, a, b, c, x[15], 0xfe2ce6e0, 10);
    STEP(I, c, d, a, b, x[ 6], 0xa3014314, 15);
    STEP(I, b, c, d, a, x[13], 0x4e0811a1, 21);
    STEP(I, a, b, c, d, x[ 4], 0xf7537e82,  6);
    STEP(I, d, a, b, c, x[11], 0xbd3af235, 10);
    STEP(I, c, d, a, b, x[ 2], 0x2ad7d2bb, 15);
    STEP(I, b, c, d, a, x[ 9], 0xeb86d391, 21);

    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
}

void md5_init(md5_ctx *ctx) {
    ctx->state[0] = 0x67452301;
    ctx->state[1] = 0xefcdab89;
    ctx->state[2] = 0x98badcfe;
    ctx->state[3] = 0x10325476;
    ctx->bitCount = 0;
    ctx->bufLen   = 0;
}

void md5_update(md5_ctx *ctx, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    ctx->bitCount += (uint64_t)len * 8;
    if (ctx->bufLen) {                       // top up a partial block
        size_t n = 64 - ctx->bufLen;
        if (n > len) n = len;
        memcpy(ctx->buf + ctx->bufLen, p, n);
        ctx->bufLen += n; p += n; len -= n;
        if (ctx->bufLen < 64) return;
        md5_transform(ctx->state, ctx->buf);
        ctx->bufLen = 0;
    }
    while (len >= 64) {
        md5_transform(ctx->state, p);
        p += 64;
        len -= 64;
    }
    memcpy(ctx->buf, p, len);
    ctx->bufLen = len;
}

void md5_final(md5_ctx *ctx, uint8_t out[16]) {
    // Padding: append 0x80 then zeros, then bit count LE (last 8 bytes).
    uint8_t tail[128] = {0};
    size_t len = ctx->bufLen;
    memcpy(tail, ctx->buf, len);
    tail[len] = 0x80;
    size_t padTo = (len < 56) ? 56 : 120;
    for (int i = 0; i < 8; i++) {
        tail[padTo + i] = (uint8_t)(ctx->bitCount >> (8 * i));
    }
    md5_transform(ctx->state, tail);
    if (padTo == 120) md5_transform(ctx->state, tail + 64);

    for (int i = 0; i < 4; i++) {
        out[i*4]     = (uint8_t)(ctx->state[i]);
        out[i*4 + 1] = (uint8_t)(ctx->state[i] >> 8);
        out[i*4 + 2] = (uint8_t)(ctx->state[i] >> 16);
        out[i*4 + 3] = (uint8_t)(ctx->state[i] >> 24);
    }
}

void md5_hash(const void *data, size_t len, uint8_t out[16]) {
    md5_ctx ctx;
    md5_init(&ctx);
    md5_update(&ctx, data, len);
    md5_final(&ctx, out);
}

void md5_hex(const uint8_t md5[16], char out[33]) {
    static const char *hex = "0123456789abcdef";
    for (int i = 0; i < 16; i++) {
        out[i*2]     = hex[(md5[i] >> 4) & 0xf];
        out[i*2 + 1] = hex[md5[i] & 0xf];
    }
    out[32] = 0;
}

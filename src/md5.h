// Minimal MD5 hash — public-domain RSA reference algorithm, cleaned up.
// Single-shot API: md5_hash(data, len, out16).
#ifndef MD5_H
#define MD5_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Compute MD5 of `data` (length `len` bytes) → 16 output bytes in `out`.
typedef struct {
    uint32_t state[4];
    uint64_t bitCount;
    uint8_t  buf[64];
    size_t   bufLen;
} md5_ctx;

// Streaming: init, then update with any chunk sizes, then final.
void md5_init(md5_ctx *ctx);
void md5_update(md5_ctx *ctx, const void *data, size_t len);
void md5_final(md5_ctx *ctx, uint8_t out[16]);

// One-shot.
void md5_hash(const void *data, size_t len, uint8_t out[16]);

// Format a 16-byte MD5 as a 32-char lowercase hex string + null. `out`
// must be at least 33 bytes.
void md5_hex(const uint8_t md5[16], char out[33]);

#ifdef __cplusplus
}
#endif

#endif

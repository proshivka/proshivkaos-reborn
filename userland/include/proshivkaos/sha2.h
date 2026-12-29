#ifndef PROSHIVKAOS_SHA2_H
#define PROSHIVKAOS_SHA2_H
#include <stddef.h>
#include <stdint.h>
typedef struct { uint32_t h[8]; uint8_t buf[64]; uint64_t len; size_t fill; } pos_sha256_t;
typedef struct { uint64_t h[8]; uint8_t buf[128]; uint64_t len; size_t fill; } pos_sha512_t;
void pos_sha256_init(pos_sha256_t *ctx);
void pos_sha256_update(pos_sha256_t *ctx, const void *data, size_t length);
void pos_sha256_final(pos_sha256_t *ctx, uint8_t out[32]);
void pos_sha256(const void *data, size_t length, uint8_t out[32]);
void pos_sha512_init(pos_sha512_t *ctx);
void pos_sha512_update(pos_sha512_t *ctx, const void *data, size_t length);
void pos_sha512_final(pos_sha512_t *ctx, uint8_t out[64]);
void pos_sha512(const void *data, size_t length, uint8_t out[64]);
#endif

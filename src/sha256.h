#ifndef C_MYSQL_SHA256_H
#define C_MYSQL_SHA256_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t state[8];
    uint64_t bitcount;
    uint8_t buffer[64];
} c_mysql_sha256_ctx;

void c_mysql_sha256_init(c_mysql_sha256_ctx *ctx);
void c_mysql_sha256_update(c_mysql_sha256_ctx *ctx, const uint8_t *data, size_t len);
void c_mysql_sha256_final(c_mysql_sha256_ctx *ctx, uint8_t out[32]);
void c_mysql_sha256(const uint8_t *data, size_t len, uint8_t out[32]);

#endif

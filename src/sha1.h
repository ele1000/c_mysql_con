#ifndef C_MYSQL_SHA1_H
#define C_MYSQL_SHA1_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t state[5];
    uint64_t count;
    uint8_t buffer[64];
} c_mysql_sha1_ctx;

void c_mysql_sha1_init(c_mysql_sha1_ctx *ctx);
void c_mysql_sha1_update(c_mysql_sha1_ctx *ctx, const uint8_t *data, size_t len);
void c_mysql_sha1_final(c_mysql_sha1_ctx *ctx, uint8_t out[20]);
void c_mysql_sha1(const uint8_t *data, size_t len, uint8_t out[20]);

#endif

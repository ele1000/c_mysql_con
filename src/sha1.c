#include "sha1.h"
#include <string.h>

#define ROL(value, bits) (((value) << (bits)) | ((value) >> (32 - (bits))))

static void c_mysql_sha1_transform(uint32_t state[5], const uint8_t block[64]) {
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
    uint32_t w[80];

    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) | ((uint32_t)block[i * 4 + 3]);
    }
    for (int i = 16; i < 80; i++) {
        w[i] = ROL(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }

    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20) { f = (b & c) | ((~b) & d); k = 0x5A827999; }
        else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
        else { f = b ^ c ^ d; k = 0xCA62C1D6; }
        uint32_t temp = ROL(a, 5) + f + e + k + w[i];
        e = d; d = c; c = ROL(b, 30); b = a; a = temp;
    }

    state[0] += a; state[1] += b; state[2] += c; state[3] += d; state[4] += e;
}

void c_mysql_sha1_init(c_mysql_sha1_ctx *ctx) {
    ctx->state[0] = 0x67452301;
    ctx->state[1] = 0xEFCDAB89;
    ctx->state[2] = 0x98BADCFE;
    ctx->state[3] = 0x10325476;
    ctx->state[4] = 0xC3D2E1F0;
    ctx->count = 0;
}

void c_mysql_sha1_update(c_mysql_sha1_ctx *ctx, const uint8_t *data, size_t len) {
    size_t i = 0;
    size_t j = (size_t)((ctx->count >> 3) & 63);
    ctx->count += (uint64_t)len << 3;
    size_t part_len = 64 - j;
    if (len >= part_len) {
        memcpy(&ctx->buffer[j], data, part_len);
        c_mysql_sha1_transform(ctx->state, ctx->buffer);
        for (i = part_len; i + 63 < len; i += 64) {
            c_mysql_sha1_transform(ctx->state, &data[i]);
        }
        j = 0;
    }
    memcpy(&ctx->buffer[j], &data[i], len - i);
}

void c_mysql_sha1_final(c_mysql_sha1_ctx *ctx, uint8_t out[20]) {
    uint8_t finalcount[8];
    for (int i = 0; i < 8; i++) {
        finalcount[i] = (uint8_t)((ctx->count >> ((7 - i) * 8)) & 255);
    }
    uint8_t c = 0x80;
    c_mysql_sha1_update(ctx, &c, 1);
    while ((ctx->count & 504) != 448) {
        c = 0x00;
        c_mysql_sha1_update(ctx, &c, 1);
    }
    c_mysql_sha1_update(ctx, finalcount, 8);
    for (int i = 0; i < 20; i++) {
        out[i] = (uint8_t)((ctx->state[i >> 2] >> ((3 - (i & 3)) * 8)) & 255);
    }
    memset(ctx, 0, sizeof(*ctx));
}

void c_mysql_sha1(const uint8_t *data, size_t len, uint8_t out[20]) {
    c_mysql_sha1_ctx ctx;
    c_mysql_sha1_init(&ctx);
    c_mysql_sha1_update(&ctx, data, len);
    c_mysql_sha1_final(&ctx, out);
}

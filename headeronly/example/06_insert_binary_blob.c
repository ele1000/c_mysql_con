/*
 * 示例 06：插入二进制数据（BLOB）
 * - 读取本地图片文件（默认 example/img1.png / img1.PNG）
 * - 以十六进制字面量（0x...）方式插入 LONGBLOB 列（适用于 COM_QUERY 文本协议）
 * - 查询并校验写入的字节数（LENGTH），再用 HEX() 读回并与原文件逐字节比对
 * - 可选：将读回的二进制导出到文件，验证往返一致性
 *
 * 用法：
 *   ./example_06_insert_binary_blob.exe [mysql_url] [image_path] [output_path]
 *
 * 参数说明：
 *   mysql_url   : MySQL/MariaDB 连接 URL（可省略，默认使用 example_common.h 中的地址）
 *   image_path  : 要插入的图片路径（可省略，默认自动尝试 example/img1.png/img1.PNG）
 *   output_path : 读回后导出的文件路径（可省略，默认 img1_from_db.png）
 */
#define C_MYSQL_CON_IMPLEMENTATION
#include "example_common.h"

#include <stdlib.h>

/* 以二进制方式读取整个文件到内存（返回 malloc 缓冲区，调用方负责 free） */
static unsigned char *read_file_binary(const char *path, size_t *out_size) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return NULL; }
    long sz = ftell(fp);
    if (sz < 0) { fclose(fp); return NULL; }
    rewind(fp);
    unsigned char *buf = (unsigned char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(fp); return NULL; }
    size_t n = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    if (n != (size_t)sz) { free(buf); return NULL; }
    buf[n] = '\0';
    *out_size = n;
    return buf;
}

/* 将内存中的二进制数据写入文件 */
static int write_file_binary(const char *path, const unsigned char *data, size_t len) {
    FILE *fp = fopen(path, "wb");
    if (!fp) return -1;
    size_t n = fwrite(data, 1, len, fp);
    fclose(fp);
    return (n == len) ? 0 : -1;
}

/* 将二进制数据编码为十六进制字符串（大写），用于拼接 SQL 的 0x... 字面量 */
static char *to_hex(const unsigned char *data, size_t len) {
    static const char hex[] = "0123456789ABCDEF";
    char *out = (char *)malloc(len * 2 + 1);
    if (!out) return NULL;
    for (size_t i = 0; i < len; i++) {
        out[i * 2] = hex[(data[i] >> 4) & 0xF];
        out[i * 2 + 1] = hex[data[i] & 0xF];
    }
    out[len * 2] = '\0';
    return out;
}

/* 将 HEX() 返回的十六进制字符串解码为二进制（用于与原始文件比对） */
static unsigned char *from_hex(const char *hex, size_t hex_len, size_t *out_len) {
    if (hex_len % 2 != 0) return NULL;
    size_t n = hex_len / 2;
    unsigned char *out = (unsigned char *)malloc(n ? n : 1);
    if (!out) return NULL;
    for (size_t i = 0; i < n; i++) {
        unsigned int v = 0;
        if (sscanf(hex + i * 2, "%2x", &v) != 1) { free(out); return NULL; }
        out[i] = (unsigned char)v;
    }
    *out_len = n;
    return out;
}

/* 选择一个存在的图片路径（兼容 img1.png / img1.PNG 以及不同工作目录） */
static const char *pick_existing_path(const char *preferred) {
    static char buf[1024];
    const char *candidates[8];
    int n = 0;
    if (preferred && preferred[0]) candidates[n++] = preferred;
    candidates[n++] = "example/img1.png";
    candidates[n++] = "example/img1.PNG";
    candidates[n++] = "img1.png";
    candidates[n++] = "img1.PNG";
    candidates[n++] = "../example/img1.png";
    candidates[n++] = "../example/img1.PNG";
    candidates[n] = NULL;
    for (int i = 0; i < n; i++) {
        FILE *fp = fopen(candidates[i], "rb");
        if (fp) { fclose(fp); strncpy(buf, candidates[i], sizeof(buf)-1); buf[sizeof(buf)-1]='\0'; return buf; }
    }
    return preferred ? preferred : "example/img1.png";
}

int main(int argc, char **argv) {
    const char *url = example_get_url(argc, argv);
    const char *img_path = pick_existing_path((argc > 2 && argv[2] && argv[2][0]) ? argv[2] : NULL);
    const char *out_path = (argc > 3 && argv[3] && argv[3][0]) ? argv[3] : "img1_from_db.png";

    printf("=== [06_insert_binary_blob] URL: %s ===\n", url);
    printf("Image path: %s\n", img_path);

    /* 1. 读取本地图片为二进制字节 */
    size_t img_size = 0;
    unsigned char *img = read_file_binary(img_path, &img_size);
    if (!img) {
        fprintf(stderr, "[ERROR] failed to read image file: %s\n", img_path);
        fprintf(stderr, "        (try passing image path as argv[2], e.g. example/img1.png)\n");
        return 1;
    }
    printf("Read image: %lu bytes\n", (unsigned long)img_size);

    /* 2. 连接数据库 */
    c_mysql_con_t *conn = NULL;
    c_mysql_error_t err;
    memset(&err, 0, sizeof(err));

    if (c_mysql_connect_url(&conn, url, &err) != 0) {
        example_log_error("c_mysql_connect_url", &err);
        free(img);
        return 1;
    }

    /* 3. 准备库与表（images 表用于存放二进制图片） */
    if (example_ensure_schema(conn, 0, &err) != 0) {
        example_log_error("example_ensure_schema", &err);
        c_mysql_close(conn); free(img); return 1;
    }

    const char *ddl =
        "CREATE TABLE IF NOT EXISTS images ("
        "  id INT UNSIGNED PRIMARY KEY AUTO_INCREMENT,"
        "  name VARCHAR(255) NOT NULL,"
        "  mime VARCHAR(64) NOT NULL DEFAULT 'image/png',"
        "  data LONGBLOB NOT NULL,"          /* 二进制数据列 */
        "  size INT UNSIGNED NOT NULL,"
        "  sha1_hex CHAR(40) NULL,"
        "  created_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP"
        ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4";
    if (c_mysql_exec(conn, ddl, NULL, NULL, &err) != 0) {
        example_log_error("create images table", &err);
        c_mysql_close(conn); free(img); return 1;
    }
    printf("Table `images` ready.\n");

    /* 4. 将二进制编码为十六进制字面量：INSERT ... VALUES ('name','image/png', 0x<hex>, <size>) */
    char *hex = to_hex(img, img_size);
    if (!hex) {
        fprintf(stderr, "[ERROR] out of memory for hex buffer\n");
        c_mysql_close(conn); free(img); return 1;
    }

    const char *prefix = "INSERT INTO images(name, mime, data, size) VALUES ('img1.png', 'image/png', 0x";
    const char *suffix_fmt = ", %lu)";
    char suffix[64];
    snprintf(suffix, sizeof(suffix), suffix_fmt, (unsigned long)img_size);

    size_t sql_len = strlen(prefix) + strlen(hex) + strlen(suffix);
    char *sql = (char *)malloc(sql_len + 1);
    if (!sql) {
        fprintf(stderr, "[ERROR] out of memory for SQL buffer\n");
        free(hex); c_mysql_close(conn); free(img); return 1;
    }
    memcpy(sql, prefix, strlen(prefix));
    memcpy(sql + strlen(prefix), hex, strlen(hex));
    memcpy(sql + strlen(prefix) + strlen(hex), suffix, strlen(suffix) + 1);

    unsigned long long affected = 0, insert_id = 0;
    if (c_mysql_exec(conn, sql, &affected, &insert_id, &err) != 0) {
        example_log_error("insert image blob", &err);
        free(sql); free(hex); c_mysql_close(conn); free(img); return 1;
    }
    printf("Inserted BLOB: affected_rows=%llu, insert_id=%llu, bytes=%lu\n",
           affected, insert_id, (unsigned long)img_size);

    free(sql);
    free(hex);

    /* 5. 读回并校验：用 LENGTH() 校验字节数，用 HEX() 取回可打印的十六进制内容 */
    c_mysql_result_t res;
    memset(&res, 0, sizeof(res));
    char q[256];
    snprintf(q, sizeof(q),
             "SELECT id, name, mime, LENGTH(data) AS blob_bytes, HEX(data) AS hex_data "
             "FROM images WHERE id=%llu", insert_id);
    if (c_mysql_query(conn, q, &res, &err) != 0) {
        example_log_error("select image back", &err);
        c_mysql_close(conn); free(img); return 1;
    }

    if (res.row_count == 0) {
        fprintf(stderr, "[ERROR] inserted row not found\n");
        c_mysql_result_free(&res); c_mysql_close(conn); free(img); return 1;
    }

    int col_name = c_mysql_result_find_col(&res, "name");
    int col_mime = c_mysql_result_find_col(&res, "mime");
    int col_len  = c_mysql_result_find_col(&res, "blob_bytes");
    int col_hex  = c_mysql_result_find_col(&res, "hex_data");

    const char *name = c_mysql_result_get_str(&res, 0, (unsigned int)col_name, "(null)");
    const char *mime = c_mysql_result_get_str(&res, 0, (unsigned int)col_mime, "(null)");
    long long blob_bytes = c_mysql_result_get_int64(&res, 0, (unsigned int)col_len, -1);
    const char *hex_data = c_mysql_result_get_str(&res, 0, (unsigned int)col_hex, "");

    printf("Read back: name=%s, mime=%s, blob_bytes=%lld\n", name, mime, blob_bytes);

    /* 6. 将 HEX() 结果解码为二进制并与原始文件逐字节比对 */
    size_t decoded_len = 0;
    unsigned char *decoded = from_hex(hex_data, strlen(hex_data), &decoded_len);
    if (!decoded) {
        fprintf(stderr, "[ERROR] failed to decode HEX(data) from result\n");
        c_mysql_result_free(&res); c_mysql_close(conn); free(img); return 1;
    }

    int same = (decoded_len == img_size && memcmp(decoded, img, img_size) == 0);
    printf("Verify: decoded_len=%lu, original_len=%lu, match=%s\n",
           (unsigned long)decoded_len, (unsigned long)img_size, same ? "YES" : "NO");

    /* 7. 比对通过则导出回文件（可用于人工确认） */
    if (same) {
        if (write_file_binary(out_path, decoded, decoded_len) == 0) {
            printf("Wrote decoded image to: %s\n", out_path);
        } else {
            printf("Warning: could not write output file: %s\n", out_path);
        }
    }

    /* 8. 清理资源 */
    free(decoded);
    c_mysql_result_free(&res);
    c_mysql_close(conn);
    free(img);

    if (!same) {
        fprintf(stderr, "[ERROR] binary round-trip mismatch\n");
        return 1;
    }
    printf("Done.\n");
    return 0;
}

#ifndef EXAMPLE_COMMON_H
#define EXAMPLE_COMMON_H

/* Header-only usage: define C_MYSQL_CON_IMPLEMENTATION in exactly one .c before including this header.
 * Each example .c defines it before including example_common.h. */
#include "../c_mysql_con.h"
#include <stdio.h>
#include <string.h>

#define EXAMPLE_DEFAULT_URL "mysql://jack:switch@127.0.0.1:3306/?charset=utf8mb4"
#define EXAMPLE_DB_NAME     "c_mysql_con_example"

static inline const char *example_get_url(int argc, char **argv) {
    if (argc > 1 && argv[1] && argv[1][0]) {
        return argv[1];
    }
    return EXAMPLE_DEFAULT_URL;
}

static inline void example_log_error(const char *step, const c_mysql_error_t *err) {
    fprintf(stderr, "[ERROR] %s -> errcode=%d, mysql_errno=%d, sqlstate=%s, msg=%s\n",
            step, err->errcode, err->mysql_errno, err->sqlstate, c_mysql_error_message(err));
}

static inline void example_print_result(const c_mysql_result_t *res) {
    if (!res->has_resultset) {
        printf("  (OK: affected_rows=%llu, insert_id=%llu, warnings=%u)\n",
               res->affected_rows, res->insert_id, res->warnings);
        return;
    }

    printf("  +--------------------------------------------------------------------------+\n");
    printf("  |");
    for (unsigned int c = 0; c < res->col_count; c++) {
        printf(" %-12s(%s) |",
               res->cols[c].name ? res->cols[c].name : "",
               res->cols[c].type ? res->cols[c].type : "");
    }
    printf("\n  +--------------------------------------------------------------------------+\n");

    for (unsigned long long r = 0; r < res->row_count; r++) {
        printf("  |");
        for (unsigned int c = 0; c < res->col_count; c++) {
            const c_mysql_cell_t *cell = c_mysql_result_cell(res, r, c);
            const char *val = (!cell || cell->is_null) ? "<NULL>" : cell->data;
            printf(" %-18s |", val);
        }
        printf("\n");
    }
    printf("  +--------------------------------------------------------------------------+\n");
    printf("  Total rows: %llu\n", res->row_count);
}

/* 确保示例库与 users 表已创建（方便每个例子单独运行） */
static inline int example_ensure_schema(c_mysql_con_t *conn, int reset_table, c_mysql_error_t *err) {
    if (c_mysql_exec(conn,
                     "CREATE DATABASE IF NOT EXISTS " EXAMPLE_DB_NAME
                     " DEFAULT CHARACTER SET utf8mb4 COLLATE utf8mb4_unicode_ci",
                     NULL, NULL, err) != 0) {
        return -1;
    }
    if (c_mysql_select_db(conn, EXAMPLE_DB_NAME, err) != 0) {
        return -1;
    }
    if (reset_table) {
        if (c_mysql_exec(conn, "DROP TABLE IF EXISTS users", NULL, NULL, err) != 0) {
            return -1;
        }
    }
    const char *ddl =
        "CREATE TABLE IF NOT EXISTS users ("
        "  id INT UNSIGNED PRIMARY KEY AUTO_INCREMENT,"
        "  username VARCHAR(64) NOT NULL UNIQUE,"
        "  email VARCHAR(128) NOT NULL,"
        "  age INT NOT NULL DEFAULT 0,"
        "  balance DECIMAL(10,2) NOT NULL DEFAULT 0.00,"
        "  bio TEXT NULL,"
        "  created_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP"
        ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4";
    return c_mysql_exec(conn, ddl, NULL, NULL, err);
}

/* 如果表为空，填充基础种子数据，确保 read/update/delete 示例单独运行时也有数据可操作 */
static inline int example_ensure_seed_data(c_mysql_con_t *conn, c_mysql_error_t *err) {
    c_mysql_result_t res;
    memset(&res, 0, sizeof(res));
    if (c_mysql_query(conn, "SELECT COUNT(*) FROM users", &res, err) != 0) {
        return -1;
    }
    long long cnt = c_mysql_result_get_int64(&res, 0, 0, 0);
    c_mysql_result_free(&res);
    if (cnt > 0) {
        return 0;
    }
    const char *seed_sql =
        "INSERT INTO users (username, email, age, balance, bio) VALUES "
        "('alice', 'alice@example.com', 24, 500.00, 'Backend engineer'),"
        "('bob', 'bob@example.com', 32, 300.75, NULL),"
        "('charlie', 'charlie@example.com', 27, 980.00, 'Database enthusiast')";
    return c_mysql_exec(conn, seed_sql, NULL, NULL, err);
}

#endif

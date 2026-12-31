/*
 * 示例 02：Create（插入数据）
 * - 字符串安全转义 c_mysql_escape_string()
 * - 单条插入并获取 last_insert_id / affected_rows
 * - 多行批量插入（含 NULL 字段）
 */
#define C_MYSQL_CON_IMPLEMENTATION
#include "example_common.h"

int main(int argc, char **argv) {
    const char *url = example_get_url(argc, argv);
    printf("=== [02_create_insert] URL: %s ===\n", url);

    c_mysql_con_t *conn = NULL;
    c_mysql_error_t err;
    memset(&err, 0, sizeof(err));

    if (c_mysql_connect_url(&conn, url, &err) != 0) {
        example_log_error("c_mysql_connect_url", &err);
        return 1;
    }

    /* 重置表结构以便重复运行观察自增 ID */
    if (example_ensure_schema(conn, 1, &err) != 0) {
        example_log_error("example_ensure_schema", &err);
        c_mysql_close(conn);
        return 1;
    }

    /* 1. 含单引号、换行符、反斜杠的字符串安全转义后单条插入 */
    const char *raw_name  = "o'connor";
    const char *raw_email = "oconnor@example.com";
    const char *raw_bio   = "C developer;\nLikes 'MySQL' & MariaDB \\ wire protocol.";

    char esc_name[128], esc_email[256], esc_bio[512];
    c_mysql_escape_string(esc_name, sizeof(esc_name), raw_name, strlen(raw_name));
    c_mysql_escape_string(esc_email, sizeof(esc_email), raw_email, strlen(raw_email));
    c_mysql_escape_string(esc_bio, sizeof(esc_bio), raw_bio, strlen(raw_bio));

    char sql[1024];
    snprintf(sql, sizeof(sql),
             "INSERT INTO users (username, email, age, balance, bio) "
             "VALUES ('%s', '%s', %d, %.2f, '%s')",
             esc_name, esc_email, 29, 1250.50, esc_bio);

    unsigned long long affected = 0, insert_id = 0;
    if (c_mysql_exec(conn, sql, &affected, &insert_id, &err) != 0) {
        example_log_error("single insert", &err);
        c_mysql_close(conn);
        return 1;
    }
    printf("Single insert OK: affected_rows=%llu, last_insert_id=%llu\n", affected, insert_id);

    /* 2. 多行批量插入（其中 bob 的 bio 为 NULL） */
    const char *batch_sql =
        "INSERT INTO users (username, email, age, balance, bio) VALUES "
        "('alice', 'alice@example.com', 24, 500.00, 'Backend engineer'),"
        "('bob', 'bob@example.com', 32, 300.75, NULL),"
        "('charlie', 'charlie@example.com', 27, 980.00, 'Database enthusiast')";

    if (c_mysql_exec(conn, batch_sql, &affected, &insert_id, &err) != 0) {
        example_log_error("batch insert", &err);
        c_mysql_close(conn);
        return 1;
    }
    printf("Batch insert OK: affected_rows=%llu, first_batch_insert_id=%llu\n", affected, insert_id);

    c_mysql_close(conn);
    printf("Done.\n");
    return 0;
}

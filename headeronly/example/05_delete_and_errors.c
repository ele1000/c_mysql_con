/*
 * 示例 05：Delete（删除数据）与服务端错误捕获
 * - 条件删除记录并检查 affected_rows
 * - 演示捕获服务端错误包（唯一键冲突 1062 & 表不存在 1146）
 */
#define C_MYSQL_CON_IMPLEMENTATION
#include "example_common.h"

int main(int argc, char **argv) {
    const char *url = example_get_url(argc, argv);
    printf("=== [05_delete_and_errors] URL: %s ===\n", url);

    c_mysql_con_t *conn = NULL;
    c_mysql_error_t err;
    memset(&err, 0, sizeof(err));

    if (c_mysql_connect_url(&conn, url, &err) != 0) {
        example_log_error("c_mysql_connect_url", &err);
        return 1;
    }

    if (example_ensure_schema(conn, 0, &err) != 0 ||
        example_ensure_seed_data(conn, &err) != 0) {
        example_log_error("prepare schema/seed", &err);
        c_mysql_close(conn);
        return 1;
    }

    /* 1. 插入一条临时记录用于删除演示 */
    unsigned long long temp_id = 0, affected = 0;
    if (c_mysql_exec(conn,
                     "INSERT INTO users (username, email, age, balance, bio) "
                     "VALUES ('temp_user', 'temp@example.com', 20, 10.00, 'To be deleted') "
                     "ON DUPLICATE KEY UPDATE age = VALUES(age)",
                     &affected, &temp_id, &err) != 0) {
        example_log_error("insert temp_user", &err);
        c_mysql_close(conn);
        return 1;
    }
    printf("Prepared `temp_user` (affected_rows=%llu, insert_id=%llu)\n", affected, temp_id);

    /* 2. 执行条件删除 DELETE */
    if (c_mysql_exec(conn, "DELETE FROM users WHERE username = 'temp_user'", &affected, NULL, &err) != 0) {
        example_log_error("delete temp_user", &err);
        c_mysql_close(conn);
        return 1;
    }
    printf("DELETE `temp_user` OK: affected_rows=%llu\n", affected);

    /* 3. 错误处理演示 A：唯一索引冲突 (Duplicate entry, errno=1062, sqlstate=23000) */
    printf("\nTesting error handling (1): Duplicate key violation...\n");
    if (c_mysql_exec(conn,
                     "INSERT INTO users (username, email) VALUES ('alice', 'dup@example.com')",
                     NULL, NULL, &err) != 0) {
        printf("  Caught expected error -> mysql_errno=%d, sqlstate=%s, errmsg=%s\n",
               err.mysql_errno, err.sqlstate, err.errmsg);
    }

    /* 4. 错误处理演示 B：查询不存在的表 (Table doesn't exist, errno=1146, sqlstate=42S02) */
    printf("\nTesting error handling (2): Query non-existent table...\n");
    c_mysql_result_t res;
    memset(&res, 0, sizeof(res));
    if (c_mysql_query(conn, "SELECT * FROM non_existent_table", &res, &err) != 0) {
        printf("  Caught expected error -> mysql_errno=%d, sqlstate=%s, errmsg=%s\n",
               err.mysql_errno, err.sqlstate, err.errmsg);
    }
    c_mysql_result_free(&res);

    /* 5. 验证发生 SQL 错误后连接仍然健康可用 */
    if (c_mysql_query(conn, "SELECT id, username, balance FROM users ORDER BY id", &res, &err) != 0) {
        example_log_error("verify remaining users", &err);
        c_mysql_close(conn);
        return 1;
    }
    printf("\nRemaining users in table (connection still healthy after SQL errors):\n");
    example_print_result(&res);
    c_mysql_result_free(&res);

    c_mysql_close(conn);
    printf("Done.\n");
    return 0;
}

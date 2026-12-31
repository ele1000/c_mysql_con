/*
 * 示例 01：连接数据库、探活（COM_PING）、初始化数据库与表结构（DDL）
 */
#define C_MYSQL_CON_IMPLEMENTATION
#include "example_common.h"

int main(int argc, char **argv) {
    const char *url = example_get_url(argc, argv);
    printf("=== [01_connect_and_schema] URL: %s ===\n", url);

    c_mysql_con_t *conn = NULL;
    c_mysql_error_t err;
    memset(&err, 0, sizeof(err));

    /* 1. 使用 URL 连接数据库 */
    if (c_mysql_connect_url(&conn, url, &err) != 0) {
        example_log_error("c_mysql_connect_url", &err);
        return 1;
    }
    printf("Connected! Server version: %s\n", c_mysql_server_version(conn));

    /* 2. 发送 COM_PING 检查连接存活 */
    if (c_mysql_ping(conn, &err) != 0) {
        example_log_error("c_mysql_ping", &err);
        c_mysql_close(conn);
        return 1;
    }
    printf("COM_PING: OK\n");

    /* 3. 重建示例数据库与 users 表 */
    if (example_ensure_schema(conn, 1, &err) != 0) {
        example_log_error("example_ensure_schema", &err);
        c_mysql_close(conn);
        return 1;
    }
    printf("Database `%s` selected and table `users` recreated.\n", EXAMPLE_DB_NAME);

    /* 4. 查看表结构 (DESCRIBE users) */
    c_mysql_result_t res;
    memset(&res, 0, sizeof(res));
    if (c_mysql_query(conn, "DESCRIBE users", &res, &err) != 0) {
        example_log_error("DESCRIBE users", &err);
        c_mysql_close(conn);
        return 1;
    }
    printf("\nTable structure (`DESCRIBE users`):\n");
    example_print_result(&res);
    c_mysql_result_free(&res);

    c_mysql_close(conn);
    printf("Done.\n");
    return 0;
}

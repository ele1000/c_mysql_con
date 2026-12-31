/*
 * 示例 03：Read（查询数据）
 * - 全量与条件过滤查询
 * - 按列名查找列索引并安全提取 int64 / double / string / NULL
 * - 聚合统计查询（COUNT / AVG / SUM）
 */
#define C_MYSQL_CON_IMPLEMENTATION
#include "example_common.h"

int main(int argc, char **argv) {
    const char *url = example_get_url(argc, argv);
    printf("=== [03_read_select] URL: %s ===\n", url);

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

    /* 1. 列表查询并打印表格 */
    c_mysql_result_t res;
    memset(&res, 0, sizeof(res));
    if (c_mysql_query(conn,
                      "SELECT id, username, email, age, balance, bio FROM users ORDER BY id",
                      &res, &err) != 0) {
        example_log_error("select all users", &err);
        c_mysql_close(conn);
        return 1;
    }
    printf("\nAll users:\n");
    example_print_result(&res);

    /* 2. 按列名提取强类型字段 */
    int col_id   = c_mysql_result_find_col(&res, "id");
    int col_user = c_mysql_result_find_col(&res, "username");
    int col_age  = c_mysql_result_find_col(&res, "age");
    int col_bal  = c_mysql_result_find_col(&res, "balance");
    int col_bio  = c_mysql_result_find_col(&res, "bio");

    printf("\nTyped extraction by column name:\n");
    for (unsigned long long r = 0; r < res.row_count; r++) {
        long long id     = c_mysql_result_get_int64(&res, r, (unsigned int)col_id, 0);
        const char *user = c_mysql_result_get_str(&res, r, (unsigned int)col_user, "");
        long long age    = c_mysql_result_get_int64(&res, r, (unsigned int)col_age, 0);
        double balance   = c_mysql_result_get_double(&res, r, (unsigned int)col_bal, 0.0);
        const c_mysql_cell_t *bio = c_mysql_result_cell(&res, r, (unsigned int)col_bio);

        printf("  Row#%llu -> id=%lld, username=%s, age=%lld, balance=%.2f, bio=%s\n",
               r, id, user, age, balance,
               (!bio || bio->is_null) ? "(NULL)" : bio->data);
    }
    c_mysql_result_free(&res);

    /* 3. 条件查询（WHERE + ORDER BY + LIMIT） */
    if (c_mysql_query(conn,
                      "SELECT id, username, balance FROM users "
                      "WHERE balance >= 500.00 ORDER BY balance DESC LIMIT 5",
                      &res, &err) != 0) {
        example_log_error("filtered select", &err);
        c_mysql_close(conn);
        return 1;
    }
    printf("\nUsers with balance >= 500.00:\n");
    example_print_result(&res);
    c_mysql_result_free(&res);

    /* 4. 聚合统计查询 */
    if (c_mysql_query(conn,
                      "SELECT COUNT(*) AS total_users, "
                      "ROUND(AVG(age), 1) AS avg_age, "
                      "SUM(balance) AS total_balance "
                      "FROM users",
                      &res, &err) != 0) {
        example_log_error("aggregate select", &err);
        c_mysql_close(conn);
        return 1;
    }
    printf("\nAggregate statistics:\n");
    example_print_result(&res);
    c_mysql_result_free(&res);

    c_mysql_close(conn);
    printf("Done.\n");
    return 0;
}

/*
 * 示例 04：Update 与事务处理（Transaction）
 * - 普通条件更新 UPDATE
 * - 事务提交（c_mysql_begin + c_mysql_commit）：转账示例
 * - 事务回滚（c_mysql_begin + c_mysql_rollback）：误更新后回滚恢复
 */
#define C_MYSQL_CON_IMPLEMENTATION
#include "example_common.h"

static int show_balances(c_mysql_con_t *conn, const char *title, c_mysql_error_t *err) {
    c_mysql_result_t res;
    memset(&res, 0, sizeof(res));
    if (c_mysql_query(conn, "SELECT id, username, balance, bio FROM users ORDER BY id", &res, err) != 0) {
        return -1;
    }
    printf("\n[%s]\n", title);
    example_print_result(&res);
    c_mysql_result_free(&res);
    return 0;
}

int main(int argc, char **argv) {
    const char *url = example_get_url(argc, argv);
    printf("=== [04_update_and_transaction] URL: %s ===\n", url);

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

    if (show_balances(conn, "Before UPDATE", &err) != 0) {
        example_log_error("show_balances", &err);
        c_mysql_close(conn);
        return 1;
    }

    /* 1. 普通条件更新 */
    unsigned long long affected = 0;
    if (c_mysql_exec(conn,
                     "UPDATE users SET balance = balance + 100.00, bio = 'Promoted' WHERE username = 'bob'",
                     &affected, NULL, &err) != 0) {
        example_log_error("update bob", &err);
        c_mysql_close(conn);
        return 1;
    }
    printf("\nDirect UPDATE 'bob' OK: affected_rows=%llu\n", affected);

    /* 2. 事务提交：alice 向 bob 转账 150.00 */
    printf("Running transaction COMMIT (alice -> bob 150.00)...\n");
    if (c_mysql_begin(conn, &err) != 0) {
        example_log_error("c_mysql_begin", &err);
        c_mysql_close(conn);
        return 1;
    }
    if (c_mysql_exec(conn, "UPDATE users SET balance = balance - 150.00 WHERE username = 'alice'", &affected, NULL, &err) != 0 ||
        c_mysql_exec(conn, "UPDATE users SET balance = balance + 150.00 WHERE username = 'bob'", &affected, NULL, &err) != 0) {
        example_log_error("transfer update", &err);
        c_mysql_rollback(conn, NULL);
        c_mysql_close(conn);
        return 1;
    }
    if (c_mysql_commit(conn, &err) != 0) {
        example_log_error("c_mysql_commit", &err);
        c_mysql_close(conn);
        return 1;
    }
    printf("Transaction COMMIT succeeded.\n");

    /* 3. 事务回滚：模拟误操作清空全表余额后回滚 */
    printf("Running transaction ROLLBACK (clear all balances -> rollback)...\n");
    if (c_mysql_begin(conn, &err) != 0) {
        example_log_error("c_mysql_begin", &err);
        c_mysql_close(conn);
        return 1;
    }
    if (c_mysql_exec(conn, "UPDATE users SET balance = 0.00", &affected, NULL, &err) != 0) {
        example_log_error("clear balances", &err);
        c_mysql_rollback(conn, NULL);
        c_mysql_close(conn);
        return 1;
    }
    printf("  (Inside tx: temporarily set %llu rows balance=0.00, rolling back now...)\n", affected);
    if (c_mysql_rollback(conn, &err) != 0) {
        example_log_error("c_mysql_rollback", &err);
        c_mysql_close(conn);
        return 1;
    }
    printf("Transaction ROLLBACK succeeded.\n");

    if (show_balances(conn, "After UPDATE & TRANSACTIONS", &err) != 0) {
        example_log_error("show_balances", &err);
        c_mysql_close(conn);
        return 1;
    }

    c_mysql_close(conn);
    printf("Done.\n");
    return 0;
}

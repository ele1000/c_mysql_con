#define C_MYSQL_CON_IMPLEMENTATION
#include "c_mysql_con.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static void print_error(const char *label, const c_mysql_error_t *err) {
    fprintf(stderr, "[%s] errcode=%d mysql_errno=%d sqlstate=%s msg=%s\n",
            label, err->errcode, err->mysql_errno, err->sqlstate, err->errmsg);
}

static int run_query(c_mysql_con_t *conn, const char *sql) {
    c_mysql_result_t res;
    c_mysql_error_t err;
    memset(&err, 0, sizeof(err));
    memset(&res, 0, sizeof(res));

    printf("\nSQL> %s\n", sql);
    if (c_mysql_query(conn, sql, &res, &err) != 0) {
        print_error("query failed", &err);
        c_mysql_result_free(&res);
        return -1;
    }

    if (!res.has_resultset) {
        printf("OK. affected_rows=%llu insert_id=%llu warnings=%u status=%u\n",
               (unsigned long long)res.affected_rows,
               (unsigned long long)res.insert_id,
               res.warnings, res.server_status);
        if (res.info) printf("info: %s\n", res.info);
        c_mysql_result_free(&res);
        return 0;
    }

    printf("Result: columns=%u rows=%llu\n", res.col_count, (unsigned long long)res.row_count);
    for (unsigned int c = 0; c < res.col_count; c++) {
        printf("%s%s", c ? "\t" : "", res.cols[c].name ? res.cols[c].name : "");
    }
    printf("\n");
    for (unsigned int c = 0; c < res.col_count; c++) {
        printf("%s%s", c ? "\t" : "", res.cols[c].type ? res.cols[c].type : "");
    }
    printf("\n");

    for (unsigned long long r = 0; r < res.row_count; r++) {
        for (unsigned int c = 0; c < res.col_count; c++) {
            c_mysql_cell_t *cell = &res.rows[r * res.col_count + c];
            const char *v = cell->is_null ? "NULL" : (cell->data ? cell->data : "");
            printf("%s%s", c ? "\t" : "", v);
        }
        printf("\n");
    }

    c_mysql_result_free(&res);
    return 0;
}

int main(int argc, char **argv) {
    const char *url = "mysql://jack:switch@127.0.0.1:3306/?charset=utf8mb4";
    if (argc > 1 && argv[1] && argv[1][0]) {
        url = argv[1];
    }

    printf("c_mysql_con test\n");
    printf("URL: %s\n", url);

    c_mysql_con_t *conn = NULL;
    c_mysql_error_t err;
    memset(&err, 0, sizeof(err));

    if (c_mysql_connect_url(&conn, url, &err) != 0) {
        print_error("connect failed", &err);
        return 1;
    }
    printf("Connected.\n");

    int rc = 0;
    if (run_query(conn, "SELECT VERSION() AS version, CURRENT_USER() AS user, DATABASE() AS db") != 0) rc = 1;
    if (run_query(conn, "SELECT 1 AS one, 'hello' AS greeting, NULL AS n") != 0) rc = 1;
    if (run_query(conn, "CREATE DATABASE IF NOT EXISTS c_mysql_con_test") != 0) rc = 1;
    if (run_query(conn, "USE c_mysql_con_test") != 0) rc = 1;
    if (run_query(conn, "DROP TABLE IF EXISTS t_demo") != 0) rc = 1;
    if (run_query(conn, "CREATE TABLE t_demo (id INT PRIMARY KEY AUTO_INCREMENT, name VARCHAR(64), v INT)") != 0) rc = 1;
    if (run_query(conn, "INSERT INTO t_demo(name,v) VALUES ('alice', 10), ('bob', 20)") != 0) rc = 1;
    if (run_query(conn, "SELECT id, name, v FROM t_demo ORDER BY id") != 0) rc = 1;
    if (run_query(conn, "UPDATE t_demo SET v = v + 1 WHERE name='alice'") != 0) rc = 1;
    if (run_query(conn, "SELECT id, name, v FROM t_demo ORDER BY id") != 0) rc = 1;
    if (run_query(conn, "DROP TABLE IF EXISTS t_demo") != 0) rc = 1;

    c_mysql_close(conn);
    printf("\nDone. rc=%d\n", rc);
    return rc;
}

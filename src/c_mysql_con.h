#ifndef C_MYSQL_CON_H
#define C_MYSQL_CON_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct c_mysql_con c_mysql_con_t;

typedef struct {
    char *data;
    size_t len;
    int is_null;
} c_mysql_cell_t;

typedef struct {
    char *name;
    char *db;
    char *table;
    char *org_name;
    char *type;
    unsigned int charsetnr;
    unsigned long length;
    unsigned int flags;
    unsigned char decimals;
} c_mysql_col_t;

typedef struct {
    c_mysql_col_t *cols;
    unsigned int col_count;
    c_mysql_cell_t *rows;      /* row-major: rows[r * col_count + c] */
    unsigned long long row_count;
    unsigned long long affected_rows;
    unsigned long long insert_id;
    unsigned int warnings;
    unsigned int server_status;
    char *info;
    int has_resultset;
} c_mysql_result_t;

typedef struct {
    int errcode;          /* 0 on success */
    int mysql_errno;      /* server errno if error packet */
    char sqlstate[6];     /* "00000" if none */
    char errmsg[512];     /* human-readable */
} c_mysql_error_t;

/* Parse a MySQL URL like mysql://user:pass@127.0.0.1:3306/dbname?charset=utf8mb4 */
int c_mysql_parse_url(const char *url,
                      char *host, size_t host_sz,
                      char *port, size_t port_sz,
                      char *user, size_t user_sz,
                      char *pass, size_t pass_sz,
                      char *db, size_t db_sz,
                      char *charset, size_t charset_sz,
                      char *err, size_t err_sz);

/* Connect/authenticate. charset can be NULL or "utf8mb4"/"utf8". */
int c_mysql_connect(c_mysql_con_t **out, const char *host, const char *port,
                    const char *user, const char *password, const char *db,
                    const char *charset, c_mysql_error_t *err);

/* Convenience: connect from URL. */
int c_mysql_connect_url(c_mysql_con_t **out, const char *url, c_mysql_error_t *err);

/* Execute a single SQL statement and fetch its result (buffered). */
int c_mysql_query(c_mysql_con_t *conn, const char *sql, c_mysql_result_t *res, c_mysql_error_t *err);

/* Execute a single SQL statement with explicit length (supports binary data). */
int c_mysql_query_len(c_mysql_con_t *conn, const char *sql, size_t sql_len,
                      c_mysql_result_t *res, c_mysql_error_t *err);

/* Execute a SQL statement without needing to inspect the result set. */
int c_mysql_exec(c_mysql_con_t *conn, const char *sql,
                 unsigned long long *affected_rows,
                 unsigned long long *insert_id,
                 c_mysql_error_t *err);

/* Ping server (COM_PING) to check if connection is alive. */
int c_mysql_ping(c_mysql_con_t *conn, c_mysql_error_t *err);

/* Change default database (COM_INIT_DB). */
int c_mysql_select_db(c_mysql_con_t *conn, const char *db, c_mysql_error_t *err);

/* Transaction helpers. */
int c_mysql_begin(c_mysql_con_t *conn, c_mysql_error_t *err);
int c_mysql_commit(c_mysql_con_t *conn, c_mysql_error_t *err);
int c_mysql_rollback(c_mysql_con_t *conn, c_mysql_error_t *err);

/* Escape string for safe embedding inside single-quoted SQL literals.
 * dst_sz must be at least (src_len * 2 + 1). Returns escaped length, or (size_t)-1 if buffer too small. */
size_t c_mysql_escape_string(char *dst, size_t dst_sz, const char *src, size_t src_len);

/* Result set cell access helpers. */
const c_mysql_cell_t *c_mysql_result_cell(const c_mysql_result_t *res,
                                          unsigned long long row,
                                          unsigned int col);
int c_mysql_result_find_col(const c_mysql_result_t *res, const char *col_name);
const char *c_mysql_result_get_str(const c_mysql_result_t *res,
                                   unsigned long long row,
                                   unsigned int col,
                                   const char *default_val);
long long c_mysql_result_get_int64(const c_mysql_result_t *res,
                                   unsigned long long row,
                                   unsigned int col,
                                   long long default_val);
double c_mysql_result_get_double(const c_mysql_result_t *res,
                                 unsigned long long row,
                                 unsigned int col,
                                 double default_val);

/* Free result contents (safe on zeroed struct). */
void c_mysql_result_free(c_mysql_result_t *res);

/* Close and free connection. */
void c_mysql_close(c_mysql_con_t *conn);

/* Return non-zero if connected. */
int c_mysql_is_connected(const c_mysql_con_t *conn);

/* Return server version string obtained during handshake. */
const char *c_mysql_server_version(const c_mysql_con_t *conn);

/* Human readable last error for quick printf. */
const char *c_mysql_error_message(const c_mysql_error_t *err);

#ifdef __cplusplus
}
#endif

#endif

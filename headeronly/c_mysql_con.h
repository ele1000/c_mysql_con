/*
 * c_mysql_con.h - Single-header C MySQL/MariaDB client (synchronous, blocking)
 *
 * Ported/adapted from Sogou Workflow MySQL protocol components (Apache-2.0).
 * This file bundles: protocol types, byteorder, stream, parser, SHA1/SHA256,
 * and the c_mysql_con connection/query API.
 *
 * USAGE (stb-style single header):
 *   In exactly ONE C/C++ source file:
 *      #define C_MYSQL_CON_IMPLEMENTATION
 *      #include "c_mysql_con.h"
 *
 *   In other files:
 *      #include "c_mysql_con.h"
 *
 * Compile (Windows/MinGW):  gcc your_app.c -lws2_32 -o your_app.exe
 * Compile (Linux):          gcc your_app.c -o your_app
 *
 * License: Apache-2.0 (inherits from Workflow protocol sources).
 */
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

#endif /* C_MYSQL_CON_H */

/* ============================================================
 * Implementation (define C_MYSQL_CON_IMPLEMENTATION in one .c)
 * ============================================================ */
#ifdef C_MYSQL_CON_IMPLEMENTATION

#if !defined(_WIN32)
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700
#endif
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <ctype.h>

#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#ifdef _MSC_VER
#pragma comment(lib, "ws2_32.lib")
#endif
typedef SOCKET c_mysql_socket_t;
#define C_MYSQL_INVALID_SOCKET INVALID_SOCKET
#else
#include <sys/types.h>
#include <sys/socket.h>
#include <netdb.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
typedef int c_mysql_socket_t;
#define C_MYSQL_INVALID_SOCKET (-1)
#endif

#ifdef __cplusplus
extern "C" {
#endif


/* ---- bundled: list.h ---- */

/*
 * Circular doubly linked list implementation.
 *
 * Some of the internal functions ("__xxx") are useful when
 * manipulating whole lists rather than single entries, as
 * sometimes we already know the next/prev entries and we can
 * generate better code by using them directly rather than
 * using the generic single-entry routines.
 */

struct list_head {
	struct list_head *next, *prev;
};

#define LIST_HEAD_INIT(name) { &(name), &(name) }

#define LIST_HEAD(name) \
	struct list_head name = LIST_HEAD_INIT(name)

/**
 * INIT_LIST_HEAD - Initialize a list_head structure
 * @list: list_head structure to be initialized.
 *
 * Initializes the list_head to point to itself.  If it is a list header,
 * the result is an empty list.
 */
static inline void INIT_LIST_HEAD(struct list_head *list)
{
	list->next = list;
	list->prev = list;
}

/*
 * Insert a new entry between two known consecutive entries. 
 *
 * This is only for internal list manipulation where we know
 * the prev/next entries already!
 */
static inline void __list_add(struct list_head *entry,
			      struct list_head *prev,
			      struct list_head *next)
{
	next->prev = entry;
	entry->next = next;
	entry->prev = prev;
	prev->next = entry;
}

/**
 * list_add - add a new entry
 * @entry: new entry to be added
 * @head: list head to add it after
 *
 * Insert a new entry after the specified head.
 * This is good for implementing stacks.
 */
static inline void list_add(struct list_head *entry, struct list_head *head)
{
	__list_add(entry, head, head->next);
}

/**
 * list_add_tail - add a new entry
 * @entry: new entry to be added
 * @head: list head to add it before
 *
 * Insert a new entry before the specified head.
 * This is useful for implementing queues.
 */
static inline void list_add_tail(struct list_head *entry,
				 struct list_head *head)
{
	__list_add(entry, head->prev, head);
}

/*
 * Delete a list entry by making the prev/next entries
 * point to each other.
 *
 * This is only for internal list manipulation where we know
 * the prev/next entries already!
 */
static inline void __list_del(struct list_head *prev, struct list_head *next)
{
	next->prev = prev;
	prev->next = next;
}

/**
 * list_del - deletes entry from list.
 * @entry: the element to delete from the list.
 * Note: list_empty() on entry does not return true after this, the entry is
 * in an undefined state.
 */
static inline void list_del(struct list_head *entry)
{
	__list_del(entry->prev, entry->next);
}

/**
 * list_move - delete from one list and add as another's head
 * @entry: the entry to move
 * @head: the head that will precede our entry
 */
static inline void list_move(struct list_head *entry, struct list_head *head)
{
	__list_del(entry->prev, entry->next);
	list_add(entry, head);
}

/**
 * list_move_tail - delete from one list and add as another's tail
 * @entry: the entry to move
 * @head: the head that will follow our entry
 */
static inline void list_move_tail(struct list_head *entry,
				  struct list_head *head)
{
	__list_del(entry->prev, entry->next);
	list_add_tail(entry, head);
}

/**
 * list_empty - tests whether a list is empty
 * @head: the list to test.
 */
static inline int list_empty(const struct list_head *head)
{
	return head->next == head;
}

static inline void __list_splice(const struct list_head *list,
				 struct list_head *prev,
				 struct list_head *next)
{
	struct list_head *first = list->next;
	struct list_head *last = list->prev;

	first->prev = prev;
	prev->next = first;

	last->next = next;
	next->prev = last;
}

/**
 * list_splice - join two lists
 * @list: the new list to add.
 * @head: the place to add it in the first list.
 */
static inline void list_splice(const struct list_head *list,
			       struct list_head *head)
{
	if (!list_empty(list))
		__list_splice(list, head, head->next);
}

/**
 * list_splice_init - join two lists and reinitialise the emptied list.
 * @list: the new list to add.
 * @head: the place to add it in the first list.
 *
 * The list at @list is reinitialised
 */
static inline void list_splice_init(struct list_head *list,
				    struct list_head *head)
{
	if (!list_empty(list)) {
		__list_splice(list, head, head->next);
		INIT_LIST_HEAD(list);
	}
}

/**
 * list_entry - get the struct for this entry
 * @ptr:	the &struct list_head pointer.
 * @type:	the type of the struct this is embedded in.
 * @member:	the name of the list_struct within the struct.
 */
#define list_entry(ptr, type, member) \
	((type *)((char *)(ptr)-(unsigned long)(&((type *)0)->member)))

/**
 * list_for_each - iterate over a list
 * @pos:	the &struct list_head to use as a loop counter.
 * @head:	the head for your list.
 */
#define list_for_each(pos, head) \
	for (pos = (head)->next; pos != (head); pos = pos->next)

/**
 * list_for_each_prev - iterate over a list backwards
 * @pos:	the &struct list_head to use as a loop counter.
 * @head:	the head for your list.
 */
#define list_for_each_prev(pos, head) \
	for (pos = (head)->prev; pos != (head); pos = pos->prev)

/**
 * list_for_each_safe - iterate over a list safe against removal of list entry
 * @pos:	the &struct list_head to use as a loop counter.
 * @n:		another &struct list_head to use as temporary storage
 * @head:	the head for your list.
 */
#define list_for_each_safe(pos, n, head) \
	for (pos = (head)->next, n = pos->next; pos != (head); \
	     pos = n, n = pos->next)

/**
 * list_for_each_entry - iterate over list of given type
 * @pos:	the type * to use as a loop counter.
 * @head:	the head for your list.
 * @member:	the name of the list_struct within the struct.
 */
#define list_for_each_entry(pos, head, member) \
	for (pos = list_entry((head)->next, typeof (*pos), member); \
	     &pos->member != (head); \
	     pos = list_entry(pos->member.next, typeof (*pos), member))

/*
 * Singly linked list implementation.
 */

struct slist_node {
	struct slist_node *next;
};

struct slist_head {
	struct slist_node first, *last;
};

#define SLIST_HEAD_INIT(name) { { (struct slist_node *)0 }, &(name).first }

#define SLIST_HEAD(name) \
	struct slist_head name = SLIST_HEAD_INIT(name)

static inline void INIT_SLIST_HEAD(struct slist_head *list)
{
	list->first.next = (struct slist_node *)0;
	list->last = &list->first;
}

static inline void slist_add_after(struct slist_node *entry,
				   struct slist_node *prev,
				   struct slist_head *list)
{
	entry->next = prev->next;
	prev->next = entry;
	if (!entry->next)
		list->last = entry;
}

static inline void slist_add_head(struct slist_node *entry,
				  struct slist_head *list)
{
	slist_add_after(entry, &list->first, list);
}

static inline void slist_add_tail(struct slist_node *entry,
				  struct slist_head *list)
{
	entry->next = (struct slist_node *)0;
	list->last->next = entry;
	list->last = entry;
}

static inline void slist_del_after(struct slist_node *prev,
				   struct slist_head *list)
{
	prev->next = prev->next->next;
	if (!prev->next)
		list->last = prev;
}

static inline void slist_del_head(struct slist_head *list)
{
	slist_del_after(&list->first, list);
}

static inline int slist_empty(const struct slist_head *list)
{
	return !list->first.next;
}

static inline void __slist_splice(const struct slist_head *list,
				  struct slist_node *prev,
				  struct slist_head *head)
{
	list->last->next = prev->next;
	prev->next = list->first.next;
	if (!list->last->next)
		head->last = list->last;
}

static inline void slist_splice(const struct slist_head *list,
				struct slist_node *prev,
				struct slist_head *head)
{
	if (!slist_empty(list))
		__slist_splice(list, prev, head);
}

static inline void slist_splice_init(struct slist_head *list,
				     struct slist_node *prev,
				     struct slist_head *head)
{
	if (!slist_empty(list)) {
		__slist_splice(list, prev, head);
		INIT_SLIST_HEAD(list);
	}
}

#define slist_entry(ptr, type, member) \
	((type *)((char *)(ptr)-(unsigned long)(&((type *)0)->member)))

#define slist_for_each(pos, head) \
	for (pos = (head)->first.next; pos; pos = pos->next)

#define slist_for_each_safe(pos, prev, head) \
	for (prev = &(head)->first, pos = prev->next; pos; \
	     prev = prev->next == pos ? pos : prev, pos = prev->next)

#define slist_for_each_entry(pos, head, member) \
	for (pos = slist_entry((head)->first.next, typeof (*pos), member); \
	     &pos->member != (struct slist_node *)0; \
	     pos = slist_entry(pos->member.next, typeof (*pos), member))


/* ---- bundled: mysql_types.h ---- */

/*
  Copyright (c) 2019 Sogou, Inc.

  Licensed under the Apache License, Version 2.0 (the "License");
  you may not use this file except in compliance with the License.
  You may obtain a copy of the License at

      http://www.apache.org/licenses/LICENSE-2.0

  Unless required by applicable law or agreed to in writing, software
  distributed under the License is distributed on an "AS IS" BASIS,
  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
  See the License for the specific language governing permissions and
  limitations under the License.

  Authors: Li Yingxin (liyingxin@sogou-inc.com)
		   Wu Jiaxu (wujiaxu@sogou-inc.com)
*/


#define MYSQL_STATE_LENGTH			5
#define MYSQL_STATE_DEFAULT			"HY000"

#define MYSQL_SERVER_MORE_RESULTS_EXIST		0x0008
#define MYSQL_SERVER_SESSION_STATE_CHANGED	0x4000

enum
{
	MYSQL_COM_SLEEP,
	MYSQL_COM_QUIT,
	MYSQL_COM_INIT_DB,
	MYSQL_COM_QUERY,
	MYSQL_COM_FIELD_LIST,
	MYSQL_COM_CREATE_DB,
	MYSQL_COM_DROP_DB,
	MYSQL_COM_REFRESH,
	MYSQL_COM_DEPRECATED_1,
	MYSQL_COM_STATISTICS,
	MYSQL_COM_PROCESS_INFO,
	MYSQL_COM_CONNECT,
	MYSQL_COM_PROCESS_KILL,
	MYSQL_COM_DEBUG,
	MYSQL_COM_PING,
	MYSQL_COM_TIME,
	MYSQL_COM_DELAYED_INSERT,
	MYSQL_COM_CHANGE_USER,
	MYSQL_COM_BINLOG_DUMP,
	MYSQL_COM_TABLE_DUMP,
	MYSQL_COM_CONNECT_OUT,
	MYSQL_COM_REGISTER_SLAVE,
	MYSQL_COM_STMT_PREPARE,
	MYSQL_COM_STMT_EXECUTE,
	MYSQL_COM_STMT_SEND_LONG_DATA,
	MYSQL_COM_STMT_CLOSE,
	MYSQL_COM_STMT_RESET,
	MYSQL_COM_SET_OPTION,
	MYSQL_COM_STMT_FETCH,
	MYSQL_COM_DAEMON,
	MYSQL_COM_BINLOG_DUMP_GTID,
	MYSQL_COM_RESET_CONNECTION,
	MYSQL_COM_CLONE,
	MYSQL_COM_END
};

// MySQL packet type
enum
{
	MYSQL_PACKET_OTHER	=	0,
	MYSQL_PACKET_OK,
	MYSQL_PACKET_NULL,
	MYSQL_PACKET_EOF,
	MYSQL_PACKET_ERROR,
	MYSQL_PACKET_GET_RESULT,
	MYSQL_PACKET_LOCAL_INLINE,
};

// MySQL cursor status
enum
{
	MYSQL_STATUS_NOT_INIT	=	0,
	MYSQL_STATUS_OK,
	MYSQL_STATUS_GET_RESULT,
	MYSQL_STATUS_ERROR,
	MYSQL_STATUS_END,
};

// Column types for MySQL
enum
{
	MYSQL_TYPE_DECIMAL	=	0,
	MYSQL_TYPE_TINY,
	MYSQL_TYPE_SHORT,
	MYSQL_TYPE_LONG,
	MYSQL_TYPE_FLOAT,
	MYSQL_TYPE_DOUBLE,
	MYSQL_TYPE_NULL,
	MYSQL_TYPE_TIMESTAMP,
	MYSQL_TYPE_LONGLONG,
	MYSQL_TYPE_INT24,
	MYSQL_TYPE_DATE,
	MYSQL_TYPE_TIME,
	MYSQL_TYPE_DATETIME,
	MYSQL_TYPE_YEAR,
	MYSQL_TYPE_NEWDATE,				// Internal to MySQL. Not used in protocol
	MYSQL_TYPE_VARCHAR,
	MYSQL_TYPE_BIT,
	MYSQL_TYPE_TIMESTAMP2,
	MYSQL_TYPE_DATETIME2,			// Internal to MySQL. Not used in protocol
	MYSQL_TYPE_TIME2,				// Internal to MySQL. Not used in protocol
	MYSQL_TYPE_TYPED_ARRAY = 244,	// Used for replication only
	MYSQL_TYPE_JSON = 245,
	MYSQL_TYPE_NEWDECIMAL = 246,
	MYSQL_TYPE_ENUM = 247,
	MYSQL_TYPE_SET = 248,
	MYSQL_TYPE_TINY_BLOB = 249,
	MYSQL_TYPE_MEDIUM_BLOB = 250,
	MYSQL_TYPE_LONG_BLOB = 251,
	MYSQL_TYPE_BLOB = 252,
	MYSQL_TYPE_VAR_STRING = 253,
	MYSQL_TYPE_STRING = 254,
	MYSQL_TYPE_GEOMETRY = 255
};

static inline const char *datatype2str(int data_type)
{
	switch (data_type)
	{
	case MYSQL_TYPE_BIT:
		return "BIT";

	case MYSQL_TYPE_BLOB:
		return "BLOB";

	case MYSQL_TYPE_DATE:
		return "DATE";

	case MYSQL_TYPE_DATETIME:
		return "DATETIME";

	case MYSQL_TYPE_NEWDECIMAL:
		return "NEWDECIMAL";

	case MYSQL_TYPE_DECIMAL:
		return "DECIMAL";

	case MYSQL_TYPE_DOUBLE:
		return "DOUBLE";

	case MYSQL_TYPE_ENUM:
		return "ENUM";

	case MYSQL_TYPE_FLOAT:
		return "FLOAT";

	case MYSQL_TYPE_GEOMETRY:
		return "GEOMETRY";

	case MYSQL_TYPE_INT24:
		return "INT24";

	case MYSQL_TYPE_JSON:
		return "JSON";

	case MYSQL_TYPE_LONG:
		return "LONG";

	case MYSQL_TYPE_LONGLONG:
		return "LONGLONG";

	case MYSQL_TYPE_LONG_BLOB:
		return "LONG_BLOB";

	case MYSQL_TYPE_MEDIUM_BLOB:
		return "MEDIUM_BLOB";

	case MYSQL_TYPE_NEWDATE:
		return "NEWDATE";

	case MYSQL_TYPE_NULL:
		return "NULL";

	case MYSQL_TYPE_SET:
		return "SET";

	case MYSQL_TYPE_SHORT:
		return "SHORT";

	case MYSQL_TYPE_STRING:
		return "STRING";

	case MYSQL_TYPE_TIME:
		return "TIME";

	case MYSQL_TYPE_TIMESTAMP:
		return "TIMESTAMP";

	case MYSQL_TYPE_TINY:
		return "TINY";

	case MYSQL_TYPE_TINY_BLOB:
		return "TINY_BLOB";

	case MYSQL_TYPE_VAR_STRING:
		return "VAR_STRING";

	case MYSQL_TYPE_YEAR:
		return "YEAR";

	default:
		return "?-unknown-?";

	}
}


/* ---- bundled: mysql_byteorder.h ---- */

/*
  Copyright (c) 2019 Sogou, Inc.

  Licensed under the Apache License, Version 2.0 (the "License");
  you may not use this file except in compliance with the License.
  You may obtain a copy of the License at

      http://www.apache.org/licenses/LICENSE-2.0

  Unless required by applicable law or agreed to in writing, software
  distributed under the License is distributed on an "AS IS" BASIS,
  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
  See the License for the specific language governing permissions and
  limitations under the License.

  Authors: Li Yingxin (liyingxin@sogou-inc.com)
*/


#include <sys/types.h>
#include <string.h>
#include <stdint.h>

#if __BYTE_ORDER == __LITTLE_ENDIAN

static inline uint16_t uint2korr(const unsigned char *A)
{
	uint16_t ret;
	memcpy(&ret, A, sizeof(ret));
	return ret;
}

static inline uint32_t uint3korr(const unsigned char *A)
{
	uint32_t ret = 0;
	memcpy(&ret, A, 3);
	return ret;
}

static inline uint32_t uint4korr(const unsigned char *A)
{
	uint32_t ret;
	memcpy(&ret, A, sizeof(ret));
	return ret;
}

static inline uint64_t uint8korr(const unsigned char *A)
{
	uint64_t ret;
	memcpy(&ret, A, sizeof(ret));
	return ret;
}

static inline void int2store(unsigned char *T, uint16_t A)
{
	memcpy(T, &A, sizeof(A));
}

static inline void int3store(unsigned char *T, uint32_t A)
{
	memcpy(T, &A, 3);
}

static inline void int4store(unsigned char *T, uint32_t A)
{
	memcpy(T, &A, sizeof(A));
}

static inline void int7store(unsigned char *T, uint64_t A)
{
	memcpy(T, &A, 7);
}

static inline void int8store(unsigned char *T, uint64_t A)
{
	memcpy(T, &A, sizeof(A));
}

#elif __BYTE_ORDER == __BIG_ENDIAN

static inline uint16_t uint2korr(const unsigned char *A)
{
	return (uint16_t)(((uint16_t)(A[0])) + ((uint16_t)(A[1]) << 8));
}

static inline uint32_t uint3korr(const unsigned char *p)
{
	return (uint32_t)(((uint32_t)(p[0])) +
		   (((uint32_t)(p[1])) << 8) +
		   (((uint32_t)(p[2])) << 16));
}

static inline uint32_t uint4korr(const unsigned char *A)
{
	return (uint32_t)(((uint32_t)(A[0])) + (((uint32_t)(A[1])) << 8) +
		   (((uint32_t)(A[2])) << 16) + (((uint32_t)(A[3])) << 24));
}

static inline uint64_t uint8korr(const unsigned char *A)
{
	return ((uint64_t)(((uint32_t)(A[0])) + (((uint32_t)(A[1])) << 8) +
		   (((uint32_t)(A[2])) << 16) + (((uint32_t)(A[3])) << 24)) +
		   (((uint64_t)(((uint32_t)(A[4])) + (((uint32_t)(A[5])) << 8) +
		   (((uint32_t)(A[6])) << 16) + (((uint32_t)(A[7])) << 24))) << 32));
}

static inline void int2store(unsigned char *T, uint16_t A)
{
	uint32_t def_temp = A;
	*(T) = (unsigned char)(def_temp);
	*(T + 1) = (unsigned char)(def_temp >> 8);
}

static inline void int3store(unsigned char *p, uint32_t x)
{
	*(p) = (unsigned char)(x);
	*(p + 1) = (unsigned char)(x >> 8);
	*(p + 2) = (unsigned char)(x >> 16);
}

static inline void int4store(unsigned char *T, uint32_t A)
{
	*(T) = (unsigned char)(A);
	*(T + 1) = (unsigned char)(A >> 8);
	*(T + 2) = (unsigned char)(A >> 16);
	*(T + 3) = (unsigned char)(A >> 24);
}

static inline void int7store(unsigned char *T, uint64_t A)
{
	*(T) = (unsigned char)(A);
	*(T + 1) = (unsigned char)(A >> 8);
	*(T + 2) = (unsigned char)(A >> 16);
	*(T + 3) = (unsigned char)(A >> 24);
	*(T + 4) = (unsigned char)(A >> 32);
	*(T + 5) = (unsigned char)(A >> 40);
	*(T + 6) = (unsigned char)(A >> 48);
}

static inline void int8store(unsigned char *T, uint64_t A)
{
	uint32_t def_temp = (uint32_t)A, def_temp2 = (uint32_t)(A >> 32);
	int4store(T, def_temp);
	int4store(T + 4, def_temp2);
}

#else
# error "unknown byte order"
#endif

// length of buffer needed to store this number [1, 3, 4, 9].
static inline unsigned int get_length_size(unsigned long long num)
{
	if (num < (unsigned long long)252LL)
		return 1;

	if (num < (unsigned long long)65536LL)
		return 3;

	if (num < (unsigned long long)16777216LL)
		return 4;

	return 9;
}

#ifdef __cplusplus
extern "C"
{
#endif

// decode encoded length integer within *end, move pos forward
int decode_length_safe(unsigned long long *res, const unsigned char **pos,
					   const unsigned char *end);

// decode encoded length string within *end, move pos forward
int decode_string(const unsigned char **str, unsigned long long *len,
				  const unsigned char **pos, const unsigned char *end);

#ifdef __cplusplus
}
#endif


/* ---- bundled: mysql_byteorder.c ---- */

/*
  Copyright (c) 2019 Sogou, Inc.

  Licensed under the Apache License, Version 2.0 (the "License");
  you may not use this file except in compliance with the License.
  You may obtain a copy of the License at

      http://www.apache.org/licenses/LICENSE-2.0

  Unless required by applicable law or agreed to in writing, software
  distributed under the License is distributed on an "AS IS" BASIS,
  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
  See the License for the specific language governing permissions and
  limitations under the License.

  Authors: Li Yingxin (liyingxin@sogou-inc.com)
*/


int decode_length_safe(unsigned long long *res, const unsigned char **pos,
					   const unsigned char *end)
{
	const unsigned char *p = *pos;

	if (p >= end)
		return 0;

	switch (*p)
	{
	default:
		*res = *p;
		*pos = p + 1;
		break;

	case 251:
		*res = (~0ULL);
		*pos = p + 1;
		break;

	case 252:
		if (p + 3 > end)
			return 0;

		*res = uint2korr(p + 1);
		*pos = p + 3;
		break;

	case 253:
		if (p + 4 > end)
			return 0;

		*res = uint3korr(p + 1);
		*pos = p + 4;
		break;

	case 254:
		if (p + 9 > end)
			return 0;

		*res = uint8korr(p + 1);
		*pos = p + 9;
		break;

	case 255:
		return -1;
	}

	return 1;
}

int decode_string(const unsigned char **str, unsigned long long *len,
				  const unsigned char **pos, const unsigned char *end)
{
	unsigned long long length;

	if (decode_length_safe(&length, pos, end) <= 0)
		return 0;

	if (length == (~0ULL))
		length = 0;

	if (*pos + length > end)
		return 0;

	*len = length;
	*str = *pos;
	*pos = *pos + length;
	return 1;
}


/* ---- bundled: mysql_stream.h ---- */

/*
  Copyright (c) 2019 Sogou, Inc.

  Licensed under the Apache License, Version 2.0 (the "License");
  you may not use this file except in compliance with the License.
  You may obtain a copy of the License at

      http://www.apache.org/licenses/LICENSE-2.0

  Unless required by applicable law or agreed to in writing, software
  distributed under the License is distributed on an "AS IS" BASIS,
  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
  See the License for the specific language governing permissions and
  limitations under the License.

  Author: Xie Han (xiehan@sogou-inc.com)
*/


#include <stdlib.h>

typedef struct __mysql_stream
{
	unsigned char head[4];
	unsigned char head_left;
	unsigned char sequence_id;  
	int payload_length;
	int payload_left;
	void *buf;
	size_t length;
	size_t bufsize;
	int (*write)(const void *, size_t *, struct __mysql_stream *);
} mysql_stream_t;

#ifdef __cplusplus
extern "C"
{
#endif

void mysql_stream_init(mysql_stream_t *stream);

#ifdef __cplusplus
}
#endif

static inline int mysql_stream_write(const void *buf, size_t *n,
									 mysql_stream_t *stream)
{
	return stream->write(buf, n, stream);
}

static inline int mysql_stream_get_seq(mysql_stream_t *stream)
{
	return stream->sequence_id;
}

static inline void mysql_stream_get_buf(const void **buf, size_t *length,
										mysql_stream_t *stream)
{
	*buf = stream->buf;
	*length = stream->length;
}

static inline void mysql_stream_deinit(mysql_stream_t *stream)
{
	free(stream->buf);
}


/* ---- bundled: mysql_stream.c ---- */

/*
  Copyright (c) 2019 Sogou, Inc.

  Licensed under the Apache License, Version 2.0 (the "License");
  you may not use this file except in compliance with the License.
  You may obtain a copy of the License at

      http://www.apache.org/licenses/LICENSE-2.0

  Unless required by applicable law or agreed to in writing, software
  distributed under the License is distributed on an "AS IS" BASIS,
  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
  See the License for the specific language governing permissions and
  limitations under the License.

  Author: Xie Han (xiehan@sogou-inc.com)
*/

#include <stdlib.h>
#include <string.h>

#define MAX(x, y)	((x) >= (y) ? (x) : (y))

static int __mysql_stream_write_payload(const void *buf, size_t *n,
										mysql_stream_t *stream);

static int __mysql_stream_write_head(const void *buf, size_t *n,
									  mysql_stream_t *stream)
{
	void *p = &stream->head[4 - stream->head_left];

	if (*n < stream->head_left)
	{
		memcpy(p, buf, *n);
		stream->head_left -= *n;
		return 0;
	}

	memcpy(p, buf, stream->head_left);
	stream->payload_length = (stream->head[2] << 16) +
							 (stream->head[1] << 8) +
							  stream->head[0];
	stream->payload_left = stream->payload_length;
	stream->sequence_id = stream->head[3];
	if (stream->bufsize < stream->length + stream->payload_left)
	{
		size_t new_size = MAX(2048, 2 * stream->bufsize);
		void *new_base;

		while (new_size < stream->length + stream->payload_left)
			new_size *= 2;

		new_base = realloc(stream->buf, new_size);
		if (!new_base)
			return -1;

		stream->buf = new_base;
		stream->bufsize = new_size;
	}

	*n = stream->head_left;
	stream->write = __mysql_stream_write_payload;
	return 0;
}

static int __mysql_stream_write_payload(const void *buf, size_t *n,
										mysql_stream_t *stream)
{
	char *p = (char *)stream->buf + stream->length;

	if (*n < (size_t)stream->payload_left)
	{
		memcpy(p, buf, *n);
		stream->length += *n;
		stream->payload_left -= (int)*n;
		return 0;
	}

	memcpy(p, buf, stream->payload_left);
	stream->length += stream->payload_left;

	*n = stream->payload_left;
	stream->head_left = 4;
	stream->write = __mysql_stream_write_head;
	return stream->payload_length != (1 << 24) - 1;
}

void mysql_stream_init(mysql_stream_t *stream)
{
	stream->head_left = 4;
	stream->sequence_id = 0;
	stream->buf = NULL;
	stream->length = 0;
	stream->bufsize = 0;
	stream->write = __mysql_stream_write_head;
}


/* ---- bundled: mysql_parser.h ---- */

/*
  Copyright (c) 2019 Sogou, Inc.

  Licensed under the Apache License, Version 2.0 (the "License");
  you may not use this file except in compliance with the License.
  You may obtain a copy of the License at

      http://www.apache.org/licenses/LICENSE-2.0

  Unless required by applicable law or agreed to in writing, software
  distributed under the License is distributed on an "AS IS" BASIS,
  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
  See the License for the specific language governing permissions and
  limitations under the License.

  Authors: Li Yingxin (liyingxin@sogou-inc.com)
*/


#include <stddef.h>

// the first byte in response message
// from 1 to 0xfa means result_set field or data_row
// NULL is sent as 0xfb, will be treated as LOCAL_INLINE
// MySQL MESSAGE STATUS
enum
{
	MYSQL_PACKET_HEADER_OK		=	0,
	MYSQL_PACKET_HEADER_NULL	= 251, //0xfb
	MYSQL_PACKET_HEADER_EOF		= 254, //0xfe
	MYSQL_PACKET_HEADER_ERROR	= 255, //0xff
};

typedef struct __mysql_field
{
	size_t name_offset;			/* Name of column */
	size_t org_name_offset;		/* Original column name, if an alias */
	size_t table_offset;		/* Table of column if column was a field */
	size_t org_table_offset;	/* Org table name, if table was an alias */
	size_t db_offset;			/* Database for table */
	size_t catalog_offset;		/* Catalog for table */
	size_t def_offset;			/* Default value (set by mysql_list_fields) */
	int length;					/* Width of column (create length) */
	int name_length;
	int org_name_length;
	int table_length;
	int org_table_length;
	int db_length;
	int catalog_length;
	int def_length;
	int flags;					/* Div flags */
	int decimals;				/* Number of decimals in field */
	int charsetnr;				/* Character set */
	int data_type;				/* Type of field. See mysql_types.h for types */
//	void *extension;
} mysql_field_t;

struct __mysql_result_set
{
	struct list_head list;
	int type;
	int server_status;

	int field_count;
	int row_count;
	size_t rows_begin_offset;
	size_t rows_end_offset;
	mysql_field_t **fields;

	unsigned long long affected_rows;
	unsigned long long insert_id;
	int warning_count;
	size_t info_offset;
	int info_len;
};

typedef struct __mysql_result_set_cursor 
{
	const struct list_head *head;
	const struct list_head *current;
} mysql_result_set_cursor_t;

typedef struct __mysql_parser
{
	size_t offset;
	int cmd;
	int packet_type;
	int (*parse)(const void *, size_t, struct __mysql_parser *);

	size_t net_state_offset;		// err packet server_state
	size_t err_msg_offset; 			// -1 for default
	int err_msg_len;				// -1 for default

	size_t local_inline_offset; 	// local inline file name
	int local_inline_length;
	const void *buf;
	int error;

	int result_set_count;
	struct list_head result_set_list;
	struct __mysql_result_set *current_result_set;
	int current_field_count;
} mysql_parser_t;

#ifdef __cplusplus
extern "C"
{
#endif

void mysql_parser_init(mysql_parser_t *parser);
void mysql_parser_deinit(mysql_parser_t *parser);

void mysql_parser_get_net_state(const char **net_state_str,
								size_t *net_state_len,
								mysql_parser_t *parser);
void mysql_parser_get_err_msg(const char **err_msg_str,
							  size_t *err_msg_len,
							  mysql_parser_t *parser);
// if append check get 0, don`t need to parse()
// if append check get 1, parse and tell them if this is all the package
//
// ret: 1: this ResultSet is received finished
//      0: this ResultSet is not recieved finished
//	   -1: system error
//	   -2: bad message error
int mysql_parser_parse(const void *buf, size_t len, mysql_parser_t *parser);

#ifdef __cplusplus
}
#endif

static inline void mysql_parser_set_command(int cmd, mysql_parser_t *parser)
{
	parser->cmd = cmd;
}

static inline void mysql_parser_get_local_inline(const char **local_inline_name,
												 size_t *local_inline_len,
												 mysql_parser_t *parser)
{
	*local_inline_name = (const char *)parser->buf + parser->local_inline_offset;
	*local_inline_len = parser->local_inline_length;
}

static inline void mysql_result_set_cursor_init(mysql_result_set_cursor_t *cursor,
												mysql_parser_t *parser)
{
	cursor->head = &parser->result_set_list;
	cursor->current = cursor->head;
}

static inline void mysql_result_set_cursor_rewind(mysql_result_set_cursor_t *cursor)
{
	cursor->current = cursor->head;
}

static inline void mysql_result_set_cursor_deinit(mysql_result_set_cursor_t *cursor)
{
	(void)cursor;
}

static inline int mysql_result_set_cursor_next(struct __mysql_result_set **result_set,
											   mysql_result_set_cursor_t *cursor)
{
	if (cursor->current->next != cursor->head)
	{
		cursor->current = cursor->current->next;
		*result_set = list_entry(cursor->current, struct __mysql_result_set, list);
		return 0;
	}
	return 1;
}


/* ---- bundled: mysql_parser.c ---- */

/*
  Copyright (c) 2019 Sogou, Inc.

  Licensed under the Apache License, Version 2.0 (the "License");
  you may not use this file except in compliance with the License.
  You may obtain a copy of the License at

      http://www.apache.org/licenses/LICENSE-2.0

  Unless required by applicable law or agreed to in writing, software
  distributed under the License is distributed on an "AS IS" BASIS,
  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
  See the License for the specific language governing permissions and
  limitations under the License.

  Authors: Li Yingxin (liyingxin@sogou-inc.com)
*/

#include <stdlib.h>

static int parse_base_packet(const void *buf, size_t len, mysql_parser_t *parser);

static int parse_error_packet(const void *buf, size_t len, mysql_parser_t *parser);

static int parse_ok_packet(const void *buf, size_t len, mysql_parser_t *parser);

static int parse_eof_packet(const void *buf, size_t len, mysql_parser_t *parser);

static int parse_field_eof_packet(const void *buf, size_t len, mysql_parser_t *parser);

static int parse_field_count(const void *buf, size_t len, mysql_parser_t *parser);

static int parse_column_def_packet(const void *buf, size_t len, mysql_parser_t *parser);

static int parse_local_inline(const void *buf, size_t len, mysql_parser_t *parser);

static int parse_row_packet(const void *buf, size_t len, mysql_parser_t *parser);

void mysql_parser_init(mysql_parser_t *parser)
{
	parser->offset = 0;
	parser->cmd = MYSQL_COM_QUERY;
	parser->packet_type = MYSQL_PACKET_OTHER;
	parser->parse = parse_base_packet;
	parser->result_set_count = 0;
	INIT_LIST_HEAD(&parser->result_set_list);
}

void mysql_parser_deinit(mysql_parser_t *parser)
{
	struct __mysql_result_set *result_set;
	struct list_head *pos, *tmp;
	int i;

	list_for_each_safe(pos, tmp, &parser->result_set_list)
	{
		result_set = list_entry(pos, struct __mysql_result_set, list);
		list_del(pos);

		if (result_set->field_count)
		{
			for (i = 0; i < result_set->field_count; i++)
				free(result_set->fields[i]);

			free(result_set->fields);
		}

		free(result_set);
	}
}

int mysql_parser_parse(const void *buf, size_t len, mysql_parser_t *parser)
{
	int ret;

	if (parser->offset >= len)
		return -2;

	do {
		ret = parser->parse(buf, len, parser);
		if (ret < 0)
			return ret;

		if (ret > 0 && parser->offset != len)
			return -2;

	} while (parser->offset < len);

	return ret;
}

void mysql_parser_get_net_state(const char **net_state_str,
								size_t *net_state_len,
								mysql_parser_t *parser)
{
	*net_state_str = (const char *)parser->buf + parser->net_state_offset;
	*net_state_len = MYSQL_STATE_LENGTH;
}

void mysql_parser_get_err_msg(const char **err_msg_str,
							  size_t *err_msg_len,
							  mysql_parser_t *parser)
{
	if (parser->err_msg_offset == (size_t)-1 && parser->err_msg_len == 0)
	{
		*err_msg_str = MYSQL_STATE_DEFAULT;
		*err_msg_len = MYSQL_STATE_LENGTH;
	} else {
		*err_msg_str = (const char *)parser->buf + parser->err_msg_offset;
		*err_msg_len = parser->err_msg_len;
	}
}

static int parse_base_packet(const void *buf, size_t len, mysql_parser_t *parser)
{
	(void)len;
	const unsigned char *p = (const unsigned char *)buf + parser->offset;

	switch (*p)
	{
	// OK PACKET
	case MYSQL_PACKET_HEADER_OK:
		parser->parse = parse_ok_packet;
		break;
	// ERR PACKET
	case MYSQL_PACKET_HEADER_ERROR:
		parser->parse = parse_error_packet;
		break;
	// EOF PACKET
	case MYSQL_PACKET_HEADER_EOF:
		parser->parse = parse_eof_packet;
		break;
	// LOCAL INFILE PACKET
	case MYSQL_PACKET_HEADER_NULL:
		// if (field_count == -1)
		parser->parse = parse_local_inline;
		break;
	default:
		parser->parse = parse_field_count;
		break;
	}

	return 0;
}

// 1:0xFF|2:err_no|1:#|5:server_state|0-512:err_msg
static int parse_error_packet(const void *buf, size_t len, mysql_parser_t *parser)
{
	const unsigned char *p = (const unsigned char *)buf + parser->offset;
	const unsigned char *buf_end = (const unsigned char *)buf + len;

	if (p + 9 > buf_end)
		return -2;

	parser->error = uint2korr(p + 1);
	p += 3;

	if (*p == '#')
	{
		p += 1;
		parser->net_state_offset = p - (const unsigned char *)buf;
		p += MYSQL_STATE_LENGTH;

		size_t msg_len = len - parser->offset - 9;
		parser->err_msg_offset = p - (const unsigned char *)buf;
		parser->err_msg_len = msg_len;
	} else {
		parser->err_msg_offset = (size_t)-1;
		parser->err_msg_len = 0;
	}

	parser->offset = len;
	parser->packet_type = MYSQL_PACKET_ERROR;
	parser->buf = buf;
	return 1;
}

// 1:0x00|1-9:affect_row|1-9:insert_id|2:server_status|2:warning_count|0-n:server_msg
static int parse_ok_packet(const void *buf, size_t len, mysql_parser_t *parser)
{
	const unsigned char *p = (const unsigned char *)buf + parser->offset;
	const unsigned char *buf_end = (const unsigned char *)buf + len;

	unsigned long long affected_rows, insert_id, info_len;
	const unsigned char *str;
	struct __mysql_result_set *result_set;
	unsigned int warning_count;
	int server_status;

	p += 1;// 0x00
	if (decode_length_safe(&affected_rows, &p, buf_end) <= 0)
		return -2;

	if (decode_length_safe(&insert_id, &p, buf_end) <= 0)
		return -2;

	if (p + 4 > buf_end)
		return -2;

	server_status = uint2korr(p);
	p += 2;
	warning_count = uint2korr(p);
	p += 2;

	if (p != buf_end)
	{
		if (decode_string(&str, &info_len, &p, buf_end) == 0)
			return -2;

		if (p != buf_end)
		{
			if (server_status & MYSQL_SERVER_SESSION_STATE_CHANGED)
			{
				const unsigned char *tmp_str;
				unsigned long long tmp_len;
				if (decode_string(&tmp_str, &tmp_len, &p, buf_end) == 0)
					return -2;
			} else
				return -2;
		}
	} else {
		str = p;
		info_len = 0;
	}

	result_set = (struct __mysql_result_set *)malloc(sizeof(struct __mysql_result_set));
	if (result_set == NULL)
		return -1;

	result_set->info_offset = str - (const unsigned char *)buf;
	result_set->info_len = info_len;
	result_set->affected_rows = (affected_rows == ~0ULL) ? 0 : affected_rows;
	result_set->insert_id = (insert_id == ~0ULL) ? 0 : insert_id;
	result_set->server_status = server_status;
	result_set->warning_count = warning_count;
	result_set->type = MYSQL_PACKET_OK;
	result_set->field_count = 0;

	list_add_tail(&result_set->list, &parser->result_set_list);
	parser->current_result_set = result_set;
	parser->result_set_count++;
	parser->packet_type = MYSQL_PACKET_OK;

	parser->buf = buf;
	parser->offset = p - (const unsigned char *)buf;

	if (server_status & MYSQL_SERVER_MORE_RESULTS_EXIST)
	{
		parser->parse = parse_base_packet;
		return 0;
	}

	return 1;
}

// 1:0xfe|2:warnings|2:status_flag
static int parse_eof_packet(const void *buf, size_t len, mysql_parser_t *parser)
{
	const unsigned char *p = (const unsigned char *)buf + parser->offset;
	const unsigned char *buf_end = (const unsigned char *)buf + len;

	if (p + 5 > buf_end)
		return -2;

	parser->offset += 5;
	parser->packet_type = MYSQL_PACKET_EOF;
	parser->buf = buf;

	int status_flag = uint2korr(p + 3);
	if (status_flag & MYSQL_SERVER_MORE_RESULTS_EXIST)
	{
		parser->parse = parse_base_packet;
		return 0;
	}

	return 1;
}

static int parse_field_eof_packet(const void *buf, size_t len, mysql_parser_t *parser)
{
	const unsigned char *p = (const unsigned char *)buf + parser->offset;
	const unsigned char *buf_end = (const unsigned char *)buf + len;

	if (p + 5 > buf_end)
		return -2;

	parser->offset += 5;
	parser->current_result_set->rows_begin_offset = parser->offset;
	parser->parse = parse_row_packet;
	return 0;
}

//raw file data
static int parse_local_inline(const void *buf, size_t len, mysql_parser_t *parser)
{
	parser->local_inline_offset = parser->offset;
	parser->local_inline_length = len - parser->offset;
	parser->offset = len;
	parser->packet_type = MYSQL_PACKET_LOCAL_INLINE;
	parser->buf = buf;
	return 1;
}

// for each field:
// NULL as 0xfb, or a length-encoded-string
static int parse_row_packet(const void *buf, size_t len, mysql_parser_t *parser)
{
	const unsigned char *p = (const unsigned char *)buf + parser->offset;
	const unsigned char *buf_end = (const unsigned char *)buf + len;

	unsigned long long cell_len;
	const unsigned char *cell_data;

	int i;

	if (*p == MYSQL_PACKET_HEADER_ERROR)
	{
		parser->parse = parse_error_packet;
		return 0;
	}

	if (*p == MYSQL_PACKET_HEADER_EOF)
	{
		parser->parse = parse_eof_packet;
		parser->current_result_set->rows_end_offset = parser->offset;

		return 0;
	}

	for (i = 0; i < parser->current_result_set->field_count; i++)
	{
		if (p >= buf_end)
			break;

		if (*p == MYSQL_PACKET_HEADER_NULL)
		{
			p++;
		} else {
			if (decode_string(&cell_data, &cell_len, &p, buf_end) == 0)
				break;
		}
	}

	if (i != parser->current_result_set->field_count)
		return -2;

	parser->current_result_set->row_count++;
	parser->offset = p - (const unsigned char *)buf;
	return 0;
}

static int parse_field_count(const void *buf, size_t len, mysql_parser_t *parser)
{
	const unsigned char *p = (const unsigned char *)buf + parser->offset;
	const unsigned char *buf_end = (const unsigned char *)buf + len;

	unsigned long long field_count;
	struct __mysql_result_set *result_set;

	if (decode_length_safe(&field_count, &p, buf_end) <= 0)
		return -2;

	field_count = (field_count == ~0ULL) ? 0 : field_count;

	if (field_count)
	{
		result_set = (struct __mysql_result_set *)malloc(sizeof (struct __mysql_result_set));
		if (result_set == NULL)
			return -1;

		result_set->fields = (mysql_field_t **)calloc(field_count, sizeof (mysql_field_t *));
		if (result_set->fields == NULL)
		{
			free(result_set);
			return -1;
		}

		result_set->field_count = field_count;
		result_set->row_count = 0;
		result_set->type = MYSQL_PACKET_GET_RESULT;

		list_add_tail(&result_set->list, &parser->result_set_list);
		parser->current_result_set = result_set;
		parser->current_field_count = 0;
		parser->result_set_count++;
		parser->packet_type = MYSQL_PACKET_GET_RESULT;

		parser->parse = parse_column_def_packet;
		parser->offset = p - (const unsigned char *)buf;
	} else {
		parser->parse = parse_ok_packet;
	}
	return 0;
}

// COLUMN DEFINATION PACKET. for one field: (after protocol 41)
// str:catalog|str:db|str:table|str:org_table|str:name|str:org_name|
// 2:charsetnr|4:length|1:type|2:flags|1:decimals|1:0x00|1:0x00|n:str(if COM_FIELD_LIST)
static int parse_column_def_packet(const void *buf, size_t len, mysql_parser_t *parser)
{
	const unsigned char *p = (const unsigned char *)buf + parser->offset;
	const unsigned char *buf_end = (const unsigned char *)buf + len;

	int flag = 0;
	const unsigned char *str;
	unsigned long long str_len;
	mysql_field_t *field = (mysql_field_t *)malloc(sizeof(mysql_field_t));

	if (!field)
		return -1;

	do {
		if (decode_string(&str, &str_len, &p, buf_end) == 0)
			break;
		field->catalog_offset = str - (const unsigned char *)buf;
		field->catalog_length = str_len;

		if (decode_string(&str, &str_len, &p, buf_end) == 0)
			break;
		field->db_offset = str - (const unsigned char *)buf;
		field->db_length = str_len;

		if (decode_string(&str, &str_len, &p, buf_end) == 0)
			break;
		field->table_offset = str - (const unsigned char *)buf;
		field->table_length = str_len;

		if (decode_string(&str, &str_len, &p, buf_end) == 0)
			break;
		field->org_table_offset = str - (const unsigned char *)buf;
		field->org_table_length = str_len;

		if (decode_string(&str, &str_len, &p, buf_end) == 0)
			break;
		field->name_offset = str - (const unsigned char *)buf;
		field->name_length = str_len;

		if (decode_string(&str, &str_len, &p, buf_end) == 0)
			break;
		field->org_name_offset = str - (const unsigned char *)buf;
		field->org_name_length = str_len;

		// the rest needs at least 13
		if (p + 13 > buf_end)
			break;

		p++; // length of the following fields (always 0x0c)
		field->charsetnr = uint2korr(p);
		field->length = uint4korr(p + 2);
		field->data_type = *(p + 6);
		field->flags = uint2korr(p + 7);
		field->decimals = (int)p[9];
		p += 12;
		// if is COM_FIELD_LIST, the rest is a string
		// 0x03 for COM_QUERY
		if (parser->cmd == MYSQL_COM_FIELD_LIST)
		{
			if (decode_string(&str, &str_len, &p, buf_end) == 0)
				break;
			field->def_offset = str - (const unsigned char *)buf;
			field->def_length = str_len;
		} else {
			field->def_offset = (size_t)-1;
			field->def_length = 0;
		}
		flag = 1;
	} while (0);

	if (flag == 0)
	{
		free(field);
		return -2;
	}

	//parser->fields.emplace_back(std::move(field));
	parser->current_result_set->fields[parser->current_field_count] = field;

	parser->offset = p - (const unsigned char *)buf;
	if (++parser->current_field_count == parser->current_result_set->field_count)
		parser->parse = parse_field_eof_packet;

	return 0;
}


/* ---- bundled: sha1.h ---- */

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t state[5];
    uint64_t count;
    uint8_t buffer[64];
} c_mysql_sha1_ctx;

void c_mysql_sha1_init(c_mysql_sha1_ctx *ctx);
void c_mysql_sha1_update(c_mysql_sha1_ctx *ctx, const uint8_t *data, size_t len);
void c_mysql_sha1_final(c_mysql_sha1_ctx *ctx, uint8_t out[20]);
void c_mysql_sha1(const uint8_t *data, size_t len, uint8_t out[20]);


/* ---- bundled: sha1.c ---- */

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


/* ---- bundled: sha256.h ---- */

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t state[8];
    uint64_t bitcount;
    uint8_t buffer[64];
} c_mysql_sha256_ctx;

void c_mysql_sha256_init(c_mysql_sha256_ctx *ctx);
void c_mysql_sha256_update(c_mysql_sha256_ctx *ctx, const uint8_t *data, size_t len);
void c_mysql_sha256_final(c_mysql_sha256_ctx *ctx, uint8_t out[32]);
void c_mysql_sha256(const uint8_t *data, size_t len, uint8_t out[32]);


/* ---- bundled: sha256.c ---- */

#include <string.h>

static const uint32_t K256[64] = {
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
    0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
    0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
    0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
    0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
    0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
    0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
};

#define ROTR(x,n) (((x) >> (n)) | ((x) << (32-(n))))
#define CH(x,y,z) (((x) & (y)) ^ (~(x) & (z)))
#define MAJ(x,y,z) (((x) & (y)) ^ ((x) & (z)) ^ ((y) & (z)))
#define EP0(x) (ROTR(x,2) ^ ROTR(x,13) ^ ROTR(x,22))
#define EP1(x) (ROTR(x,6) ^ ROTR(x,11) ^ ROTR(x,25))
#define SIG0(x) (ROTR(x,7) ^ ROTR(x,18) ^ ((x) >> 3))
#define SIG1(x) (ROTR(x,17) ^ ROTR(x,19) ^ ((x) >> 10))

static void c_mysql_sha256_transform(c_mysql_sha256_ctx *ctx, const uint8_t data[]) {
    uint32_t a,b,c,d,e,f,g,h,t1,t2,m[64];
    for (int i = 0, j = 0; i < 16; ++i, j += 4)
        m[i] = ((uint32_t)data[j] << 24) | ((uint32_t)data[j+1] << 16) | ((uint32_t)data[j+2] << 8) | ((uint32_t)data[j+3]);
    for (int i = 16; i < 64; ++i)
        m[i] = SIG1(m[i-2]) + m[i-7] + SIG0(m[i-15]) + m[i-16];
    a=ctx->state[0]; b=ctx->state[1]; c=ctx->state[2]; d=ctx->state[3];
    e=ctx->state[4]; f=ctx->state[5]; g=ctx->state[6]; h=ctx->state[7];
    for (int i = 0; i < 64; ++i) {
        t1 = h + EP1(e) + CH(e,f,g) + K256[i] + m[i];
        t2 = EP0(a) + MAJ(a,b,c);
        h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    ctx->state[0]+=a; ctx->state[1]+=b; ctx->state[2]+=c; ctx->state[3]+=d;
    ctx->state[4]+=e; ctx->state[5]+=f; ctx->state[6]+=g; ctx->state[7]+=h;
}

void c_mysql_sha256_init(c_mysql_sha256_ctx *ctx) {
    ctx->bitcount = 0;
    ctx->state[0]=0x6a09e667u; ctx->state[1]=0xbb67ae85u; ctx->state[2]=0x3c6ef372u; ctx->state[3]=0xa54ff53au;
    ctx->state[4]=0x510e527fu; ctx->state[5]=0x9b05688cu; ctx->state[6]=0x1f83d9abu; ctx->state[7]=0x5be0cd19u;
}

void c_mysql_sha256_update(c_mysql_sha256_ctx *ctx, const uint8_t *data, size_t len) {
    size_t i = 0;
    size_t j = (size_t)((ctx->bitcount >> 3) & 63);
    ctx->bitcount += (uint64_t)len << 3;
    size_t part = 64 - j;
    if (len >= part) {
        memcpy(&ctx->buffer[j], data, part);
        c_mysql_sha256_transform(ctx, ctx->buffer);
        for (i = part; i + 63 < len; i += 64) c_mysql_sha256_transform(ctx, &data[i]);
        j = 0;
    }
    memcpy(&ctx->buffer[j], &data[i], len - i);
}

void c_mysql_sha256_final(c_mysql_sha256_ctx *ctx, uint8_t out[32]) {
    uint64_t bitcount = ctx->bitcount;
    size_t i = (size_t)((bitcount >> 3) & 63);
    ctx->buffer[i++] = 0x80;
    if (i > 56) {
        while (i < 64) ctx->buffer[i++] = 0;
        c_mysql_sha256_transform(ctx, ctx->buffer);
        i = 0;
    }
    while (i < 56) ctx->buffer[i++] = 0;
    for (int j = 0; j < 8; j++) ctx->buffer[63-j] = (uint8_t)(bitcount >> (8*j));
    c_mysql_sha256_transform(ctx, ctx->buffer);
    for (i = 0; i < 4; ++i) {
        for (int j = 0; j < 8; ++j) out[i + j*4] = (uint8_t)((ctx->state[j] >> (24 - i * 8)) & 0xff);
    }
    memset(ctx, 0, sizeof(*ctx));
}

void c_mysql_sha256(const uint8_t *data, size_t len, uint8_t out[32]) {
    c_mysql_sha256_ctx ctx;
    c_mysql_sha256_init(&ctx);
    c_mysql_sha256_update(&ctx, data, len);
    c_mysql_sha256_final(&ctx, out);
}


/* ---- bundled: c_mysql_con implementation ---- */

/* Capability flags */
#define MYSQL_CAPFLAG_CLIENT_LONG_PASSWORD      0x00000001
#define MYSQL_CAPFLAG_CLIENT_FOUND_ROWS         0x00000002
#define MYSQL_CAPFLAG_CLIENT_LONG_FLAG          0x00000004
#define MYSQL_CAPFLAG_CLIENT_CONNECT_WITH_DB    0x00000008
#define MYSQL_CAPFLAG_CLIENT_LOCAL_FILES        0x00000080
#define MYSQL_CAPFLAG_CLIENT_PROTOCOL_41        0x00000200
#define MYSQL_CAPFLAG_CLIENT_SECURE_CONNECTION  0x00008000
#define MYSQL_CAPFLAG_CLIENT_MULTI_STATEMENTS   0x00010000
#define MYSQL_CAPFLAG_CLIENT_MULTI_RESULTS      0x00020000
#define MYSQL_CAPFLAG_CLIENT_PS_MULTI_RESULTS   0x00040000
#define MYSQL_CAPFLAG_CLIENT_PLUGIN_AUTH        0x00080000

#define MYSQL_CHARSET_UTF8    33
#define MYSQL_CHARSET_UTF8MB4 45
#define MYSQL_CHARSET_BINARY  63

#define C_MYSQL_DEFAULT_PORT "3306"
#define C_MYSQL_RECV_CHUNK 8192

struct c_mysql_con {
    c_mysql_socket_t fd;
    int connected;
    uint8_t seqid;
    uint32_t capability_flags;
    char charset_name[32];
    char server_version[128];
};

static void c_mysql_set_error(c_mysql_error_t *err, int code, int mysql_errno,
                              const char *sqlstate, const char *msg) {
    if (!err) return;
    err->errcode = code;
    err->mysql_errno = mysql_errno;
    if (sqlstate && sqlstate[0]) {
        strncpy(err->sqlstate, sqlstate, 5);
        err->sqlstate[5] = '\0';
    } else {
        strcpy(err->sqlstate, "00000");
    }
    if (!msg) msg = "unknown error";
    strncpy(err->errmsg, msg, sizeof(err->errmsg) - 1);
    err->errmsg[sizeof(err->errmsg) - 1] = '\0';
}

const char *c_mysql_error_message(const c_mysql_error_t *err) {
    if (!err) return "unknown error";
    return err->errmsg[0] ? err->errmsg : "unknown error";
}

const char *c_mysql_server_version(const c_mysql_con_t *conn) {
    if (!conn) return "";
    return conn->server_version;
}

static void c_mysql_set_sys_error(c_mysql_error_t *err, int code, const char *prefix) {
    char buf[512];
#ifdef _WIN32
    int e = WSAGetLastError();
    snprintf(buf, sizeof(buf), "%s: winsock error %d", prefix, e);
#else
    snprintf(buf, sizeof(buf), "%s: %s", prefix, strerror(errno));
#endif
    c_mysql_set_error(err, code, 0, "HY000", buf);
}

static int c_mysql_socket_init(void) {
#ifdef _WIN32
    static int inited = 0;
    if (!inited) {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return -1;
        inited = 1;
    }
#endif
    return 0;
}

static void c_mysql_socket_close(c_mysql_socket_t fd) {
    if (fd == C_MYSQL_INVALID_SOCKET) return;
#ifdef _WIN32
    closesocket(fd);
#else
    close(fd);
#endif
}

static int c_mysql_send_all(c_mysql_socket_t fd, const unsigned char *buf, size_t len, c_mysql_error_t *err) {
    size_t off = 0;
    while (off < len) {
#ifdef _WIN32
        int n = send(fd, (const char *)buf + off, (int)(len - off), 0);
#else
        ssize_t n = send(fd, (const char *)buf + off, len - off, 0);
        if (n < 0 && errno == EINTR) continue;
#endif
        if (n <= 0) {
            c_mysql_set_sys_error(err, -1, "send failed");
            return -1;
        }
        off += (size_t)n;
    }
    return 0;
}

static int c_mysql_recv_some(c_mysql_socket_t fd, unsigned char *buf, size_t cap, c_mysql_error_t *err) {
    for (;;) {
#ifdef _WIN32
        int n = recv(fd, (char *)buf, (int)cap, 0);
#else
        ssize_t n = recv(fd, (char *)buf, cap, 0);
        if (n < 0 && errno == EINTR) continue;
#endif
        if (n == 0) {
            c_mysql_set_error(err, -2, 0, "HY000", "connection closed by peer");
            return -2;
        }
        if (n < 0) {
            c_mysql_set_sys_error(err, -1, "recv failed");
            return -1;
        }
        return (int)n;
    }
}

static int c_mysql_send_packet(c_mysql_con_t *conn, const unsigned char *payload, size_t len,
                               uint8_t *seqid_inout, c_mysql_error_t *err) {
    size_t off = 0;
    uint8_t seq = seqid_inout ? *seqid_inout : conn->seqid;
    if (len == 0) {
        unsigned char hdr[4];
        int3store(hdr, 0);
        hdr[3] = seq++;
        if (c_mysql_send_all(conn->fd, hdr, 4, err) != 0) return -1;
    } else {
        while (off < len) {
            size_t chunk = len - off;
            if (chunk > 0xFFFFFF) chunk = 0xFFFFFF;
            unsigned char hdr[4];
            int3store(hdr, (uint32_t)chunk);
            hdr[3] = seq++;
            if (c_mysql_send_all(conn->fd, hdr, 4, err) != 0) return -1;
            if (c_mysql_send_all(conn->fd, payload + off, chunk, err) != 0) return -1;
            off += chunk;
            if (chunk == 0xFFFFFF && off == len) {
                /* exact multiple: trailing empty packet */
                int3store(hdr, 0);
                hdr[3] = seq++;
                if (c_mysql_send_all(conn->fd, hdr, 4, err) != 0) return -1;
            }
        }
    }
    if (seqid_inout) *seqid_inout = seq;
    else conn->seqid = seq;
    return 0;
}

static int c_mysql_read_packet(c_mysql_con_t *conn, mysql_stream_t *stream,
                               const unsigned char **out_buf, size_t *out_len,
                               c_mysql_error_t *err) {
    unsigned char tmp[C_MYSQL_RECV_CHUNK];
    for (;;) {
        int n = c_mysql_recv_some(conn->fd, tmp, sizeof(tmp), err);
        if (n < 0) return n;
        size_t off = 0;
        while (off < (size_t)n) {
            size_t consumed = (size_t)n - off;
            int r = mysql_stream_write(tmp + off, &consumed, stream);
            if (r < 0) {
                c_mysql_set_error(err, -1, 0, "HY000", "stream buffer allocation failed");
                return -1;
            }
            off += consumed;
            if (r > 0) {
                const void *p = NULL;
                size_t l = 0;
                mysql_stream_get_buf(&p, &l, stream);
                conn->seqid = (uint8_t)(mysql_stream_get_seq(stream) + 1);
                *out_buf = (const unsigned char *)p;
                *out_len = l;
                return 1;
            }
        }
    }
}

/* Read a complete MySQL packet and return ownership of the payload buffer.
 * seqid is updated on conn. */
static int c_mysql_read_payload(c_mysql_con_t *conn, unsigned char **out, size_t *out_len, c_mysql_error_t *err) {
    mysql_stream_t stream;
    mysql_stream_init(&stream);
    const unsigned char *buf = NULL;
    size_t len = 0;
    int r = c_mysql_read_packet(conn, &stream, &buf, &len, err);
    if (r < 0) {
        mysql_stream_deinit(&stream);
        return r;
    }
    if (stream.buf) {
        /* Transfer buffer ownership directly without extra malloc + memcpy */
        *out = (unsigned char *)stream.buf;
        *out_len = len;
        stream.buf = NULL;
        mysql_stream_deinit(&stream);
        return 0;
    }
    unsigned char *empty = (unsigned char *)malloc(1);
    mysql_stream_deinit(&stream);
    if (!empty) {
        c_mysql_set_error(err, -1, 0, "HY000", "out of memory");
        return -1;
    }
    *out = empty;
    *out_len = 0;
    return 0;
}

static void c_mysql_native_password_auth(const char *password, const unsigned char seed[20], unsigned char out[20]) {
    if (!password || password[0] == '\0') {
        memset(out, 0, 20);
        return;
    }
    unsigned char stage1[20];
    unsigned char stage2[20];
    unsigned char combined[40];
    c_mysql_sha1((const unsigned char *)password, strlen(password), stage1);
    c_mysql_sha1(stage1, 20, stage2);
    memcpy(combined, seed, 20);
    memcpy(combined + 20, stage2, 20);
    unsigned char hash3[20];
    c_mysql_sha1(combined, 40, hash3);
    for (int i = 0; i < 20; i++) out[i] = stage1[i] ^ hash3[i];
}

static void c_mysql_caching_sha2_auth(const char *password, const unsigned char seed[20], unsigned char out[32]) {
    if (!password || password[0] == '\0') {
        memset(out, 0, 32);
        return;
    }
    unsigned char stage1[32];
    unsigned char stage2[32];
    unsigned char combined[52];
    unsigned char hash3[32];
    c_mysql_sha256((const unsigned char *)password, strlen(password), stage1);
    c_mysql_sha256(stage1, 32, stage2);
    memcpy(combined, stage2, 32);
    memcpy(combined + 32, seed, 20);
    c_mysql_sha256(combined, 52, hash3);
    for (int i = 0; i < 32; i++) out[i] = stage1[i] ^ hash3[i];
}

static uint8_t c_mysql_charset_code(const char *charset) {
    if (!charset || !charset[0]) return MYSQL_CHARSET_UTF8MB4;
    if (strcmp(charset, "utf8mb4") == 0) return MYSQL_CHARSET_UTF8MB4;
    if (strcmp(charset, "utf8") == 0) return MYSQL_CHARSET_UTF8;
    if (strcmp(charset, "binary") == 0) return MYSQL_CHARSET_BINARY;
    return MYSQL_CHARSET_UTF8MB4;
}

static int c_mysql_parse_handshake(const unsigned char *buf, size_t len,
                                   uint8_t *protocol_version,
                                   uint32_t *capability_flags,
                                   uint8_t *charset,
                                   uint16_t *status_flags,
                                   unsigned char seed_out[20],
                                   char *auth_plugin, size_t auth_plugin_sz,
                                   char *server_version, size_t sv_sz,
                                   c_mysql_error_t *err) {
    const unsigned char *p = buf;
    const unsigned char *end = buf + len;
    if (p >= end) { c_mysql_set_error(err, -2, 0, "HY000", "empty handshake packet"); return -1; }
    *protocol_version = *p++;
    if (*protocol_version == 255) {
        if (p + 2 > end) { c_mysql_set_error(err, -2, 0, "HY000", "bad handshake error packet"); return -1; }
        int code = (int)uint2korr(p);
        p += 2;
        char sqlstate[6] = "HY000";
        const char *msg = (const char *)p;
        size_t msglen = (size_t)(end - p);
        if (p < end && *p == '#') {
            p++;
            if (p + 5 <= end) {
                memcpy(sqlstate, p, 5); sqlstate[5] = '\0';
                p += 5;
                msg = (const char *)p;
                msglen = (size_t)(end - p);
            }
        }
        char m[512]; size_t cpy = msglen < sizeof(m)-1 ? msglen : sizeof(m)-1;
        memcpy(m, msg, cpy); m[cpy] = '\0';
        c_mysql_set_error(err, -1, code, sqlstate, m);
        return -1;
    }
    if (*protocol_version != 10) {
        c_mysql_set_error(err, -1, 0, "HY000", "unsupported mysql protocol version");
        return -1;
    }
    const unsigned char *sv = p;
    while (p < end && *p) p++;
    if (p >= end) { c_mysql_set_error(err, -2, 0, "HY000", "bad handshake (server version)"); return -1; }
    if (server_version && sv_sz) {
        size_t n = (size_t)(p - sv); if (n >= sv_sz) n = sv_sz - 1;
        memcpy(server_version, sv, n); server_version[n] = '\0';
    }
    p++;
    if (p + 4 + 8 + 1 + 2 + 1 + 2 + 2 + 1 + 10 > end) {
        c_mysql_set_error(err, -2, 0, "HY000", "handshake packet too short");
        return -1;
    }
    p += 4; /* connection id */
    memcpy(seed_out, p, 8);
    p += 8;
    p += 1; /* filler */
    uint16_t cap_low = uint2korr(p); p += 2;
    *charset = *p++;
    *status_flags = uint2korr(p); p += 2;
    uint16_t cap_high = uint2korr(p); p += 2;
    *capability_flags = ((uint32_t)cap_high << 16) | cap_low;
    uint8_t auth_len = 0;
    if (*capability_flags & MYSQL_CAPFLAG_CLIENT_PLUGIN_AUTH) {
        auth_len = *p++;
    } else {
        p++;
    }
    p += 10; /* reserved */
    size_t part2_len = 0;
    if (*capability_flags & MYSQL_CAPFLAG_CLIENT_SECURE_CONNECTION) {
        part2_len = 13;
        if (auth_len > 8) {
            size_t total = auth_len;
            part2_len = total - 8;
        }
        if (p + part2_len > end) { c_mysql_set_error(err, -2, 0, "HY000", "handshake auth data truncated"); return -1; }
        size_t copy_n = part2_len > 13 ? 13 : part2_len;
        size_t seed2 = copy_n > 12 ? 12 : copy_n;
        memcpy(seed_out + 8, p, seed2);
        p += part2_len;
    }
    auth_plugin[0] = '\0';
    if ((*capability_flags & MYSQL_CAPFLAG_CLIENT_PLUGIN_AUTH) && p < end) {
        const unsigned char *ns = p;
        while (p < end && *p) p++;
        size_t nlen = (size_t)(p - ns);
        if (nlen >= auth_plugin_sz) nlen = auth_plugin_sz - 1;
        memcpy(auth_plugin, ns, nlen);
        auth_plugin[nlen] = '\0';
    } else {
        strncpy(auth_plugin, "mysql_native_password", auth_plugin_sz - 1);
        auth_plugin[auth_plugin_sz - 1] = '\0';
    }
    return 0;
}

static int c_mysql_read_err_packet(const unsigned char *payload, size_t len, c_mysql_error_t *err) {
    if (len < 3) { c_mysql_set_error(err, -2, 0, "HY000", "malformed error packet"); return -1; }
    const unsigned char *p = payload + 1;
    int code = (int)uint2korr(p);
    p += 2;
    char sqlstate[6] = "HY000";
    const unsigned char *end = payload + len;
    if (p < end && *p == '#') {
        p++;
        if (p + 5 <= end) {
            memcpy(sqlstate, p, 5); sqlstate[5] = '\0';
            p += 5;
        }
    }
    size_t mlen = (size_t)(end - p);
    char m[512]; size_t cpy = mlen < sizeof(m)-1 ? mlen : sizeof(m)-1;
    memcpy(m, p, cpy); m[cpy] = '\0';
    c_mysql_set_error(err, -1, code, sqlstate, m);
    return -1;
}

static int c_mysql_encode_auth_token(const char *plugin, const char *password,
                                     const unsigned char seed[20],
                                     unsigned char out[32], uint8_t *out_len,
                                     c_mysql_error_t *err) {
    if (!password || !password[0]) {
        *out_len = 0;
        return 0;
    }
    if (!plugin || !plugin[0] || strcmp(plugin, "mysql_native_password") == 0) {
        c_mysql_native_password_auth(password, seed, out);
        *out_len = 20;
        return 0;
    }
    if (strcmp(plugin, "caching_sha2_password") == 0) {
        c_mysql_caching_sha2_auth(password, seed, out);
        *out_len = 32;
        return 0;
    }
    char msg[256];
    snprintf(msg, sizeof(msg), "unsupported auth plugin '%s' (supported: mysql_native_password, caching_sha2_password)", plugin);
    c_mysql_set_error(err, -1, 0, "HY000", msg);
    return -1;
}

static int c_mysql_do_handshake(c_mysql_con_t *conn, const char *user, const char *password,
                                const char *db, uint8_t charset, c_mysql_error_t *err) {
    unsigned char *payload = NULL;
    size_t len = 0;
    if (c_mysql_read_payload(conn, &payload, &len, err) != 0) return -1;

    uint8_t proto = 0;
    uint32_t caps = 0;
    uint8_t srv_charset = 0;
    uint16_t status = 0;
    unsigned char seed[20];
    char auth_plugin[64];
    memset(seed, 0, sizeof(seed));
    auth_plugin[0] = '\0';
    conn->server_version[0] = '\0';

    if (c_mysql_parse_handshake(payload, len, &proto, &caps, &srv_charset, &status,
                                seed, auth_plugin, sizeof(auth_plugin),
                                conn->server_version, sizeof(conn->server_version), err) != 0) {
        free(payload);
        return -1;
    }
    free(payload);

    uint32_t client_caps = MYSQL_CAPFLAG_CLIENT_PROTOCOL_41 |
                           MYSQL_CAPFLAG_CLIENT_SECURE_CONNECTION |
                           MYSQL_CAPFLAG_CLIENT_PLUGIN_AUTH |
                           MYSQL_CAPFLAG_CLIENT_MULTI_RESULTS |
                           MYSQL_CAPFLAG_CLIENT_MULTI_STATEMENTS |
                           MYSQL_CAPFLAG_CLIENT_PS_MULTI_RESULTS |
                           MYSQL_CAPFLAG_CLIENT_LOCAL_FILES;
    if (db && db[0]) client_caps |= MYSQL_CAPFLAG_CLIENT_CONNECT_WITH_DB;

    const char *plugin_to_use = auth_plugin[0] ? auth_plugin : "mysql_native_password";
    unsigned char auth_resp[32];
    uint8_t auth_len = 0;
    if (c_mysql_encode_auth_token(plugin_to_use, password, seed, auth_resp, &auth_len, err) != 0) {
        return -1;
    }

    size_t user_len = user ? strlen(user) : 0;
    size_t db_len = (db && db[0]) ? strlen(db) : 0;
    size_t plugin_len = strlen(plugin_to_use);
    size_t pkt_len = 4 + 4 + 1 + 23 + (user_len + 1) + 1 + auth_len + (db_len ? (db_len + 1) : 0) + (plugin_len + 1);
    unsigned char *pkt = (unsigned char *)malloc(pkt_len);
    if (!pkt) { c_mysql_set_error(err, -1, 0, "HY000", "out of memory"); return -1; }
    unsigned char *w = pkt;

    int4store(w, client_caps); w += 4;
    int4store(w, 0x01000000); w += 4; /* max packet size 16MB */
    *w++ = charset;
    memset(w, 0, 23); w += 23;
    if (user_len) { memcpy(w, user, user_len); w += user_len; }
    *w++ = 0;
    *w++ = auth_len;
    if (auth_len) { memcpy(w, auth_resp, auth_len); w += auth_len; }
    if (db_len) { memcpy(w, db, db_len); w += db_len; *w++ = 0; }
    memcpy(w, plugin_to_use, plugin_len); w += plugin_len;
    *w++ = 0;

    size_t actual_len = (size_t)(w - pkt);
    uint8_t seq = conn->seqid;
    int sr = c_mysql_send_packet(conn, pkt, actual_len, &seq, err);
    free(pkt);
    if (sr != 0) return -1;
    conn->seqid = seq;

    unsigned char *resp = NULL;
    size_t resp_len = 0;
    if (c_mysql_read_payload(conn, &resp, &resp_len, err) != 0) return -1;

    if (resp_len == 0) {
        free(resp);
        c_mysql_set_error(err, -2, 0, "HY000", "empty auth response");
        return -1;
    }

    unsigned char first = resp[0];
    if (first == 0x00) {
        free(resp);
        conn->capability_flags = caps;
        conn->connected = 1;
        return 0;
    }
    if (first == 0xFF) {
        c_mysql_read_err_packet(resp, resp_len, err);
        free(resp);
        return -1;
    }
    if (first == 0x01 && resp_len >= 2 && resp[1] == 0x03) {
        /* caching_sha2_password fast auth success, read following OK packet */
        free(resp);
        unsigned char *ok_resp = NULL;
        size_t ok_len = 0;
        if (c_mysql_read_payload(conn, &ok_resp, &ok_len, err) != 0) return -1;
        if (ok_len > 0 && ok_resp[0] == 0x00) {
            free(ok_resp);
            conn->capability_flags = caps;
            conn->connected = 1;
            return 0;
        }
        if (ok_len > 0 && ok_resp[0] == 0xFF) {
            c_mysql_read_err_packet(ok_resp, ok_len, err);
            free(ok_resp);
            return -1;
        }
        free(ok_resp);
        c_mysql_set_error(err, -1, 0, "HY000", "unexpected packet after caching_sha2 fast auth");
        return -1;
    }
    if (first == 0xFE) {
        const unsigned char *p = resp + 1;
        const unsigned char *end = resp + resp_len;
        const unsigned char *ns = p;
        while (p < end && *p) p++;
        char plugin2[64];
        size_t nlen = (size_t)(p - ns);
        if (nlen >= sizeof(plugin2)) nlen = sizeof(plugin2) - 1;
        memcpy(plugin2, ns, nlen); plugin2[nlen] = '\0';
        if (p < end) p++;
        unsigned char seed2[20]; memset(seed2, 0, sizeof(seed2));
        size_t remain = (size_t)(end - p);
        if (remain >= 20) memcpy(seed2, p, 20);
        else if (remain > 0) memcpy(seed2, p, remain);

        unsigned char auth2[32];
        uint8_t a2len = 0;
        if (c_mysql_encode_auth_token(plugin2, password, seed2, auth2, &a2len, err) != 0) {
            free(resp);
            return -1;
        }
        free(resp);
        uint8_t seq2 = conn->seqid;
        if (c_mysql_send_packet(conn, a2len ? auth2 : NULL, a2len, &seq2, err) != 0) return -1;
        conn->seqid = seq2;

        unsigned char *resp2 = NULL; size_t resp2_len = 0;
        if (c_mysql_read_payload(conn, &resp2, &resp2_len, err) != 0) return -1;
        if (resp2_len > 0 && resp2[0] == 0x00) {
            free(resp2);
            conn->capability_flags = caps;
            conn->connected = 1;
            return 0;
        }
        if (resp2_len >= 2 && resp2[0] == 0x01 && resp2[1] == 0x03) {
            free(resp2);
            unsigned char *ok_resp = NULL; size_t ok_len = 0;
            if (c_mysql_read_payload(conn, &ok_resp, &ok_len, err) != 0) return -1;
            if (ok_len > 0 && ok_resp[0] == 0x00) {
                free(ok_resp);
                conn->capability_flags = caps;
                conn->connected = 1;
                return 0;
            }
            if (ok_len > 0 && ok_resp[0] == 0xFF) {
                c_mysql_read_err_packet(ok_resp, ok_len, err);
                free(ok_resp);
                return -1;
            }
            free(ok_resp);
            c_mysql_set_error(err, -1, 0, "HY000", "unexpected packet after auth switch fast auth");
            return -1;
        }
        if (resp2_len > 0 && resp2[0] == 0xFF) {
            c_mysql_read_err_packet(resp2, resp2_len, err);
            free(resp2);
            return -1;
        }
        free(resp2);
        c_mysql_set_error(err, -1, 0, "HY000", "unexpected auth switch response");
        return -1;
    }

    char msg[128];
    snprintf(msg, sizeof(msg), "unexpected auth response packet type 0x%02x", (unsigned)first);
    c_mysql_set_error(err, -1, 0, "HY000", msg);
    free(resp);
    return -1;
}

int c_mysql_connect(c_mysql_con_t **out, const char *host, const char *port,
                    const char *user, const char *password, const char *db,
                    const char *charset, c_mysql_error_t *err) {
    if (!out) {
        c_mysql_set_error(err, -1, 0, "HY000", "out pointer is NULL");
        return -1;
    }
    *out = NULL;
    if (!host || !host[0]) host = "127.0.0.1";
    if (!port || !port[0]) port = C_MYSQL_DEFAULT_PORT;
    if (!user) user = "";
    if (!password) password = "";
    if (!db) db = "";

    char *endp = NULL;
    long port_num = strtol(port, &endp, 10);
    if (endp == port || *endp != '\0' || port_num <= 0 || port_num > 65535) {
        c_mysql_set_error(err, -1, 0, "HY000", "invalid port number");
        return -1;
    }

    if (c_mysql_socket_init() != 0) {
        c_mysql_set_error(err, -1, 0, "HY000", "socket init failed");
        return -1;
    }

#ifdef _WIN32
    struct addrinfo hints;
    struct addrinfo *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_family = AF_UNSPEC;
    int gai = getaddrinfo(host, port, &hints, &res);
    if (gai != 0) {
        char msg[256];
        snprintf(msg, sizeof(msg), "getaddrinfo(%s:%s) failed: %s", host, port, gai_strerrorA(gai));
        c_mysql_set_error(err, -1, 0, "HY000", msg);
        return -1;
    }
    c_mysql_socket_t fd = C_MYSQL_INVALID_SOCKET;
    struct addrinfo *rp;
    for (rp = res; rp != NULL; rp = rp->ai_next) {
        fd = (c_mysql_socket_t)socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (fd == C_MYSQL_INVALID_SOCKET) continue;
        if (connect(fd, rp->ai_addr, (int)rp->ai_addrlen) == 0) break;
        c_mysql_socket_close(fd);
        fd = C_MYSQL_INVALID_SOCKET;
    }
    freeaddrinfo(res);
    if (fd == C_MYSQL_INVALID_SOCKET) {
        c_mysql_set_sys_error(err, -1, "connect failed");
        return -1;
    }
#else
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((unsigned short)port_num);
    unsigned long addr = inet_addr(host);
    if (addr == INADDR_NONE) {
        struct hostent *he = gethostbyname(host);
        if (!he || !he->h_addr_list || !he->h_addr_list[0]) {
            char msg[256];
            snprintf(msg, sizeof(msg), "resolve host failed: %s", host);
            c_mysql_set_error(err, -1, 0, "HY000", msg);
            return -1;
        }
        memcpy(&sa.sin_addr, he->h_addr_list[0], (size_t)he->h_length);
    } else {
        sa.sin_addr.s_addr = addr;
    }
    c_mysql_socket_t fd = (c_mysql_socket_t)socket(AF_INET, SOCK_STREAM, 0);
    if (fd == C_MYSQL_INVALID_SOCKET) {
        c_mysql_set_sys_error(err, -1, "socket failed");
        return -1;
    }
    if (connect(fd, (struct sockaddr *)&sa, (int)sizeof(sa)) != 0) {
        c_mysql_set_sys_error(err, -1, "connect failed");
        c_mysql_socket_close(fd);
        return -1;
    }
#endif

    c_mysql_con_t *conn = (c_mysql_con_t *)calloc(1, sizeof(*conn));
    if (!conn) {
        c_mysql_socket_close(fd);
        c_mysql_set_error(err, -1, 0, "HY000", "out of memory");
        return -1;
    }
    conn->fd = fd;
    conn->connected = 0;
    conn->seqid = 0;
    strncpy(conn->charset_name, (charset && charset[0]) ? charset : "utf8mb4", sizeof(conn->charset_name) - 1);

    if (c_mysql_do_handshake(conn, user, password, db, c_mysql_charset_code(conn->charset_name), err) != 0) {
        c_mysql_socket_close(fd);
        free(conn);
        return -1;
    }

    c_mysql_set_error(err, 0, 0, "00000", "");
    *out = conn;
    return 0;
}

static char *c_mysql_strdup_range(const char *base, size_t off, size_t len) {
    char *s = (char *)malloc(len + 1);
    if (!s) return NULL;
    if (len && base) memcpy(s, base + off, len);
    s[len] = '\0';
    return s;
}

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + c - 'a';
    if (c >= 'A' && c <= 'F') return 10 + c - 'A';
    return -1;
}

static void c_mysql_urldecode(const char *src, size_t len, char *dst, size_t dst_sz) {
    size_t di = 0;
    if (!dst || dst_sz == 0) return;
    for (size_t i = 0; i < len && di + 1 < dst_sz; i++) {
        if (src[i] == '%' && i + 2 < len) {
            int hi = hexval(src[i+1]);
            int lo = hexval(src[i+2]);
            if (hi >= 0 && lo >= 0) { dst[di++] = (char)((hi << 4) | lo); i += 2; continue; }
        }
        if (src[i] == '+') { dst[di++] = ' '; continue; }
        dst[di++] = src[i];
    }
    dst[di] = '\0';
}

static void c_mysql_copy_str(char *dst, size_t dst_sz, const char *src) {
    if (!dst || dst_sz == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    strncpy(dst, src, dst_sz - 1);
    dst[dst_sz - 1] = '\0';
}

int c_mysql_parse_url(const char *url,
                      char *host, size_t host_sz,
                      char *port, size_t port_sz,
                      char *user, size_t user_sz,
                      char *pass, size_t pass_sz,
                      char *db, size_t db_sz,
                      char *charset, size_t charset_sz,
                      char *err, size_t err_sz) {
    if (host && host_sz) host[0] = '\0';
    if (port && port_sz) port[0] = '\0';
    if (user && user_sz) user[0] = '\0';
    if (pass && pass_sz) pass[0] = '\0';
    if (db && db_sz) db[0] = '\0';
    if (charset && charset_sz) charset[0] = '\0';
    if (!url) { c_mysql_copy_str(err, err_sz, "url is NULL"); return -1; }
    const char *p = url;
    const char *scheme_end = strstr(p, "://");
    if (!scheme_end) { c_mysql_copy_str(err, err_sz, "invalid url: missing scheme"); return -1; }
    size_t scheme_len = (size_t)(scheme_end - p);
    if (!(scheme_len == 5 && strncmp(p, "mysql", 5) == 0) &&
        !(scheme_len == 7 && strncmp(p, "mariadb", 7) == 0)) {
        c_mysql_copy_str(err, err_sz, "invalid url: scheme must be mysql:// or mariadb://");
        return -1;
    }
    p = scheme_end + 3;
    const char *slash = strchr(p, '/');
    const char *qmark = strchr(p, '?');
    const char *authority_end = p + strlen(p);
    if (slash && slash < authority_end) authority_end = slash;
    if (qmark && qmark < authority_end) authority_end = qmark;

    const char *at = NULL;
    for (const char *t = authority_end; t > p; --t) {
        if (t[-1] == '@') { at = t - 1; break; }
    }
    const char *hostport = p;
    if (at) {
        const char *colon = NULL;
        for (const char *t = p; t < at; ++t) { if (*t == ':') { colon = t; break; } }
        if (colon) {
            c_mysql_urldecode(p, (size_t)(colon - p), user, user_sz);
            c_mysql_urldecode(colon + 1, (size_t)(at - (colon + 1)), pass, pass_sz);
        } else {
            c_mysql_urldecode(p, (size_t)(at - p), user, user_sz);
        }
        hostport = at + 1;
    }
    if (*hostport == '[') {
        const char *rb = strchr(hostport, ']');
        if (!rb || rb >= authority_end) { c_mysql_copy_str(err, err_sz, "invalid url: bad ipv6 host"); return -1; }
        if (host && host_sz > 0) {
            size_t hlen = (size_t)(rb - hostport - 1);
            if (hlen >= host_sz) hlen = host_sz - 1;
            memcpy(host, hostport + 1, hlen); host[hlen] = '\0';
        }
        if (rb + 1 < authority_end && rb[1] == ':' && port && port_sz > 0) {
            size_t plen = (size_t)(authority_end - (rb + 2));
            if (plen >= port_sz) plen = port_sz - 1;
            memcpy(port, rb + 2, plen); port[plen] = '\0';
        }
    } else {
        const char *colon = NULL;
        for (const char *t = authority_end; t > hostport; --t) {
            if (t[-1] == ':') { colon = t - 1; break; }
        }
        if (colon) {
            if (host && host_sz > 0) {
                size_t hlen = (size_t)(colon - hostport);
                if (hlen >= host_sz) hlen = host_sz - 1;
                memcpy(host, hostport, hlen); host[hlen] = '\0';
            }
            if (port && port_sz > 0) {
                size_t plen = (size_t)(authority_end - (colon + 1));
                if (plen >= port_sz) plen = port_sz - 1;
                memcpy(port, colon + 1, plen); port[plen] = '\0';
            }
        } else if (host && host_sz > 0) {
            size_t hlen = (size_t)(authority_end - hostport);
            if (hlen >= host_sz) hlen = host_sz - 1;
            memcpy(host, hostport, hlen); host[hlen] = '\0';
        }
    }

    const char *path = slash && slash < (url + strlen(url)) ? slash : NULL;
    if (path) {
        const char *path_end = qmark ? qmark : (url + strlen(url));
        if (path_end > path + 1) {
            c_mysql_urldecode(path + 1, (size_t)(path_end - (path + 1)), db, db_sz);
        }
    }
    if (qmark) {
        const char *q = qmark + 1;
        const char *qend = url + strlen(url);
        while (q < qend) {
            const char *amp = memchr(q, '&', (size_t)(qend - q));
            const char *pair_end = amp ? amp : qend;
            const char *eq = memchr(q, '=', (size_t)(pair_end - q));
            const char *k = q;
            size_t klen = eq ? (size_t)(eq - q) : (size_t)(pair_end - q);
            const char *v = eq ? eq + 1 : pair_end;
            size_t vlen = (size_t)(pair_end - v);
            char key[64], val[64];
            c_mysql_urldecode(k, klen, key, sizeof(key));
            c_mysql_urldecode(v, vlen, val, sizeof(val));
            if (strcmp(key, "character_set") == 0 || strcmp(key, "charset") == 0) {
                c_mysql_copy_str(charset, charset_sz, val);
            } else if (strcmp(key, "user") == 0 && user && !user[0]) {
                c_mysql_copy_str(user, user_sz, val);
            } else if (strcmp(key, "password") == 0 && pass && !pass[0]) {
                c_mysql_copy_str(pass, pass_sz, val);
            }
            q = pair_end + (amp ? 1 : 0);
        }
    }

    if (host && host_sz > 0 && !host[0]) c_mysql_copy_str(host, host_sz, "127.0.0.1");
    if (port && port_sz > 0 && !port[0]) c_mysql_copy_str(port, port_sz, C_MYSQL_DEFAULT_PORT);
    if (charset && charset_sz > 0 && !charset[0]) c_mysql_copy_str(charset, charset_sz, "utf8mb4");
    return 0;
}

void c_mysql_result_free(c_mysql_result_t *res) {
    if (!res) return;
    if (res->rows && res->col_count) {
        unsigned long long total = res->row_count * res->col_count;
        for (unsigned long long i = 0; i < total; i++) {
            free(res->rows[i].data);
        }
    }
    free(res->rows);
    if (res->cols) {
        for (unsigned int i = 0; i < res->col_count; i++) {
            free(res->cols[i].name);
            free(res->cols[i].db);
            free(res->cols[i].table);
            free(res->cols[i].org_name);
            free(res->cols[i].type);
        }
    }
    free(res->cols);
    free(res->info);
    memset(res, 0, sizeof(*res));
}

static int c_mysql_fill_result(const mysql_parser_t *parser, c_mysql_result_t *res, c_mysql_error_t *err) {
    if (res) memset(res, 0, sizeof(*res));
    if (parser->packet_type == MYSQL_PACKET_ERROR) {
        const char *msg = NULL; size_t mlen = 0;
        mysql_parser_get_err_msg(&msg, &mlen, (mysql_parser_t *)parser);
        char m[512]; size_t c = mlen < sizeof(m)-1 ? mlen : sizeof(m)-1;
        memcpy(m, msg, c); m[c] = '\0';
        c_mysql_set_error(err, -1, parser->error, "HY000", m);
        if (parser->net_state_offset && err) {
            const char *st = (const char *)parser->buf + parser->net_state_offset;
            memcpy(err->sqlstate, st, 5); err->sqlstate[5] = '\0';
        }
        return -1;
    }

    if (!res) {
        c_mysql_set_error(err, 0, 0, "00000", "");
        return 0;
    }

    mysql_result_set_cursor_t cursor;
    struct __mysql_result_set *rs = NULL;
    mysql_result_set_cursor_init(&cursor, (mysql_parser_t *)parser);
    if (mysql_result_set_cursor_next(&rs, &cursor) != 0 || !rs) {
        res->has_resultset = 0;
        c_mysql_set_error(err, 0, 0, "00000", "");
        return 0;
    }

    if (rs->type == MYSQL_PACKET_OK) {
        res->has_resultset = 0;
        res->affected_rows = rs->affected_rows;
        res->insert_id = rs->insert_id;
        res->warnings = (unsigned int)rs->warning_count;
        res->server_status = (unsigned int)rs->server_status;
        if (rs->info_len > 0 && parser->buf) {
            res->info = c_mysql_strdup_range((const char *)parser->buf, rs->info_offset, (size_t)rs->info_len);
            if (!res->info) {
                c_mysql_set_error(err, -1, 0, "HY000", "out of memory");
                return -1;
            }
        }
        c_mysql_set_error(err, 0, 0, "00000", "");
        return 0;
    }
    if (rs->type != MYSQL_PACKET_GET_RESULT) {
        c_mysql_set_error(err, -1, 0, "HY000", "unexpected mysql packet type");
        return -1;
    }

    res->has_resultset = 1;
    res->affected_rows = 0;
    res->insert_id = 0;
    res->warnings = 0;
    res->server_status = (unsigned int)rs->server_status;
    res->col_count = (unsigned int)rs->field_count;
    res->row_count = (unsigned long long)rs->row_count;

    if (res->col_count > 0) {
        res->cols = (c_mysql_col_t *)calloc(res->col_count, sizeof(c_mysql_col_t));
        if (!res->cols) { c_mysql_set_error(err, -1, 0, "HY000", "out of memory"); goto fail; }
        for (unsigned int i = 0; i < res->col_count; i++) {
            const mysql_field_t *f = rs->fields[i];
            const char *base = (const char *)parser->buf;
            res->cols[i].name = c_mysql_strdup_range(base, f->name_offset, (size_t)f->name_length);
            res->cols[i].org_name = c_mysql_strdup_range(base, f->org_name_offset, (size_t)f->org_name_length);
            res->cols[i].db = c_mysql_strdup_range(base, f->db_offset, (size_t)f->db_length);
            res->cols[i].table = c_mysql_strdup_range(base, f->table_offset, (size_t)f->table_length);
            const char *t = datatype2str(f->data_type);
            res->cols[i].type = c_mysql_strdup_range(t, 0, strlen(t));
            if (!res->cols[i].name || !res->cols[i].org_name || !res->cols[i].db ||
                !res->cols[i].table || !res->cols[i].type) {
                c_mysql_set_error(err, -1, 0, "HY000", "out of memory");
                goto fail;
            }
            res->cols[i].charsetnr = (unsigned int)f->charsetnr;
            res->cols[i].length = (unsigned long)f->length;
            res->cols[i].flags = (unsigned int)f->flags;
            res->cols[i].decimals = (unsigned char)f->decimals;
        }
    }

    if (res->row_count > 0 && res->col_count > 0) {
        if (res->row_count > (SIZE_MAX / sizeof(c_mysql_cell_t)) / res->col_count) {
            c_mysql_set_error(err, -1, 0, "HY000", "result set size overflow");
            goto fail;
        }
        unsigned long long total = res->row_count * res->col_count;
        res->rows = (c_mysql_cell_t *)calloc((size_t)total, sizeof(c_mysql_cell_t));
        if (!res->rows) { c_mysql_set_error(err, -1, 0, "HY000", "out of memory"); goto fail; }

        const unsigned char *p = (const unsigned char *)parser->buf + rs->rows_begin_offset;
        const unsigned char *end = (const unsigned char *)parser->buf + rs->rows_end_offset;
        for (unsigned long long r = 0; r < res->row_count; r++) {
            for (unsigned int c = 0; c < res->col_count; c++) {
                if (p >= end) { c_mysql_set_error(err, -2, 0, "HY000", "truncated row data"); goto fail; }
                if (*p == MYSQL_PACKET_HEADER_NULL) {
                    p++;
                    res->rows[r * res->col_count + c].is_null = 1;
                    res->rows[r * res->col_count + c].data = NULL;
                    res->rows[r * res->col_count + c].len = 0;
                } else {
                    const unsigned char *cell = NULL;
                    unsigned long long clen = 0;
                    int dr = decode_string(&cell, &clen, &p, end);
                    if (dr <= 0) { c_mysql_set_error(err, -2, 0, "HY000", "malformed row data"); goto fail; }
                    char *copy = (char *)malloc((size_t)clen + 1);
                    if (!copy) { c_mysql_set_error(err, -1, 0, "HY000", "out of memory"); goto fail; }
                    if (clen) memcpy(copy, cell, (size_t)clen);
                    copy[clen] = '\0';
                    res->rows[r * res->col_count + c].is_null = 0;
                    res->rows[r * res->col_count + c].data = copy;
                    res->rows[r * res->col_count + c].len = (size_t)clen;
                }
            }
        }
    }

    c_mysql_set_error(err, 0, 0, "00000", "");
    return 0;
fail:
    c_mysql_result_free(res);
    return -1;
}

static int c_mysql_feed_parser(mysql_stream_t *stream, mysql_parser_t *parser,
                               const unsigned char *data, size_t n,
                               int *done, c_mysql_error_t *err) {
    size_t off = 0;
    while (off < n) {
        size_t consumed = n - off;
        int r = mysql_stream_write(data + off, &consumed, stream);
        if (r < 0) {
            c_mysql_set_error(err, -1, 0, "HY000", "stream buffer allocation failed");
            return -1;
        }
        off += consumed;
        if (r > 0) {
            const void *buf = NULL; size_t blen = 0;
            mysql_stream_get_buf(&buf, &blen, stream);
            int pr = mysql_parser_parse(buf, blen, parser);
            if (pr < 0) {
                if (pr == -2) c_mysql_set_error(err, -2, 0, "HY000", "malformed mysql packet");
                else c_mysql_set_error(err, -1, 0, "HY000", "mysql parser error");
                return -1;
            }
            if (pr == 1) { *done = 1; return 0; }
        }
    }
    return 0;
}

static int c_mysql_send_command(c_mysql_con_t *conn, uint8_t cmd,
                                const void *arg, size_t arg_len,
                                c_mysql_result_t *res, c_mysql_error_t *err) {
    if (res) memset(res, 0, sizeof(*res));
    if (!conn || !c_mysql_is_connected(conn)) {
        c_mysql_set_error(err, -1, 0, "HY000", "not connected");
        return -1;
    }

    size_t payload_len = 1 + arg_len;
    unsigned char *payload = (unsigned char *)malloc(payload_len);
    if (!payload) { c_mysql_set_error(err, -1, 0, "HY000", "out of memory"); return -1; }
    payload[0] = cmd;
    if (arg_len && arg) memcpy(payload + 1, arg, arg_len);

    uint8_t seq = 0;
    int sr = c_mysql_send_packet(conn, payload, payload_len, &seq, err);
    free(payload);
    if (sr != 0) {
        conn->connected = 0;
        return -1;
    }
    conn->seqid = seq;

    mysql_stream_t stream;
    mysql_stream_init(&stream);
    mysql_parser_t parser;
    mysql_parser_init(&parser);
    mysql_parser_set_command(cmd, &parser);

    int done = 0;
    int rc = 0;
    unsigned char tmp[C_MYSQL_RECV_CHUNK];
    while (!done) {
        int n = c_mysql_recv_some(conn->fd, tmp, sizeof(tmp), err);
        if (n < 0) { rc = -1; conn->connected = 0; break; }
        if (c_mysql_feed_parser(&stream, &parser, tmp, (size_t)n, &done, err) != 0) { rc = -1; break; }
    }

    parser.buf = stream.buf;
    if (rc == 0) {
        rc = c_mysql_fill_result(&parser, res, err);
    }

    mysql_parser_deinit(&parser);
    mysql_stream_deinit(&stream);
    return rc;
}

int c_mysql_query_len(c_mysql_con_t *conn, const char *sql, size_t sql_len,
                      c_mysql_result_t *res, c_mysql_error_t *err) {
    if (!sql) { sql = ""; sql_len = 0; }
    return c_mysql_send_command(conn, MYSQL_COM_QUERY, sql, sql_len, res, err);
}

int c_mysql_query(c_mysql_con_t *conn, const char *sql, c_mysql_result_t *res, c_mysql_error_t *err) {
    if (!sql) sql = "";
    return c_mysql_query_len(conn, sql, strlen(sql), res, err);
}

int c_mysql_exec(c_mysql_con_t *conn, const char *sql,
                 unsigned long long *affected_rows,
                 unsigned long long *insert_id,
                 c_mysql_error_t *err) {
    c_mysql_result_t res;
    memset(&res, 0, sizeof(res));
    if (c_mysql_query(conn, sql, &res, err) != 0) {
        c_mysql_result_free(&res);
        return -1;
    }
    if (affected_rows) *affected_rows = res.affected_rows;
    if (insert_id) *insert_id = res.insert_id;
    c_mysql_result_free(&res);
    return 0;
}

int c_mysql_ping(c_mysql_con_t *conn, c_mysql_error_t *err) {
    return c_mysql_send_command(conn, MYSQL_COM_PING, NULL, 0, NULL, err);
}

int c_mysql_select_db(c_mysql_con_t *conn, const char *db, c_mysql_error_t *err) {
    if (!db || !db[0]) {
        c_mysql_set_error(err, -1, 0, "HY000", "database name is empty");
        return -1;
    }
    return c_mysql_send_command(conn, MYSQL_COM_INIT_DB, db, strlen(db), NULL, err);
}

int c_mysql_begin(c_mysql_con_t *conn, c_mysql_error_t *err) {
    return c_mysql_exec(conn, "START TRANSACTION", NULL, NULL, err);
}

int c_mysql_commit(c_mysql_con_t *conn, c_mysql_error_t *err) {
    return c_mysql_exec(conn, "COMMIT", NULL, NULL, err);
}

int c_mysql_rollback(c_mysql_con_t *conn, c_mysql_error_t *err) {
    return c_mysql_exec(conn, "ROLLBACK", NULL, NULL, err);
}

size_t c_mysql_escape_string(char *dst, size_t dst_sz, const char *src, size_t src_len) {
    if (!dst || dst_sz == 0) return (size_t)-1;
    if (!src && src_len > 0) return (size_t)-1;
    size_t di = 0;
    for (size_t i = 0; i < src_len; i++) {
        char c = src[i];
        char esc = 0;
        switch (c) {
            case '\0': esc = '0'; break;
            case '\n': esc = 'n'; break;
            case '\r': esc = 'r'; break;
            case '\\': esc = '\\'; break;
            case '\'': esc = '\''; break;
            case '\"': esc = '\"'; break;
            case '\x1a': esc = 'Z'; break;
            default: esc = 0; break;
        }
        if (esc) {
            if (di + 2 >= dst_sz) { dst[0] = '\0'; return (size_t)-1; }
            dst[di++] = '\\';
            dst[di++] = esc;
        } else {
            if (di + 1 >= dst_sz) { dst[0] = '\0'; return (size_t)-1; }
            dst[di++] = c;
        }
    }
    dst[di] = '\0';
    return di;
}

const c_mysql_cell_t *c_mysql_result_cell(const c_mysql_result_t *res,
                                          unsigned long long row,
                                          unsigned int col) {
    if (!res || !res->has_resultset || !res->rows) return NULL;
    if (row >= res->row_count || col >= res->col_count) return NULL;
    return &res->rows[row * res->col_count + col];
}

int c_mysql_result_find_col(const c_mysql_result_t *res, const char *col_name) {
    if (!res || !res->cols || !col_name) return -1;
    for (unsigned int i = 0; i < res->col_count; i++) {
        if (res->cols[i].name && strcmp(res->cols[i].name, col_name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

const char *c_mysql_result_get_str(const c_mysql_result_t *res,
                                   unsigned long long row,
                                   unsigned int col,
                                   const char *default_val) {
    const c_mysql_cell_t *cell = c_mysql_result_cell(res, row, col);
    if (!cell || cell->is_null || !cell->data) return default_val;
    return cell->data;
}

long long c_mysql_result_get_int64(const c_mysql_result_t *res,
                                   unsigned long long row,
                                   unsigned int col,
                                   long long default_val) {
    const c_mysql_cell_t *cell = c_mysql_result_cell(res, row, col);
    if (!cell || cell->is_null || !cell->data || !cell->data[0]) return default_val;
    char *endp = NULL;
    long long val = strtoll(cell->data, &endp, 10);
    if (endp == cell->data) return default_val;
    return val;
}

double c_mysql_result_get_double(const c_mysql_result_t *res,
                                 unsigned long long row,
                                 unsigned int col,
                                 double default_val) {
    const c_mysql_cell_t *cell = c_mysql_result_cell(res, row, col);
    if (!cell || cell->is_null || !cell->data || !cell->data[0]) return default_val;
    char *endp = NULL;
    double val = strtod(cell->data, &endp);
    if (endp == cell->data) return default_val;
    return val;
}

int c_mysql_connect_url(c_mysql_con_t **out, const char *url, c_mysql_error_t *err) {
    char host[256]={0}, port[32]={0}, user[256]={0}, pass[256]={0}, db[256]={0}, charset[64]={0}, perr[256]={0};
    if (c_mysql_parse_url(url, host, sizeof(host), port, sizeof(port), user, sizeof(user), pass, sizeof(pass),
                          db, sizeof(db), charset, sizeof(charset), perr, sizeof(perr)) != 0) {
        c_mysql_set_error(err, -1, 0, "HY000", perr[0] ? perr : "invalid url");
        return -1;
    }
    return c_mysql_connect(out, host, port, user, pass, db, charset, err);
}

int c_mysql_is_connected(const c_mysql_con_t *conn) {
    return conn && conn->connected && conn->fd != C_MYSQL_INVALID_SOCKET;
}

void c_mysql_close(c_mysql_con_t *conn) {
    if (!conn) return;
    if (conn->fd != C_MYSQL_INVALID_SOCKET) {
        unsigned char quit = MYSQL_COM_QUIT;
        uint8_t seq = 0;
        c_mysql_error_t e; memset(&e, 0, sizeof(e));
        c_mysql_send_packet(conn, &quit, 1, &seq, &e);
        c_mysql_socket_close(conn->fd);
        conn->fd = C_MYSQL_INVALID_SOCKET;
    }
    conn->connected = 0;
    free(conn);
}


#ifdef __cplusplus
}
#endif

#endif /* C_MYSQL_CON_IMPLEMENTATION */

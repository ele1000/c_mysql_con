# c_mysql_con

ai生成的代码应该开源，这些项目平时没空做，用ai生成，希望对大家有帮助。

> https://jakub.jankiewicz.org/blog/ai-code-open-source/

基于 `https://github.com/sogou/workflow` 中的 MySQL 协议/连接相关模块移植的 **C 语言 MySQL/MariaDB 连接模块**（同步、阻塞式）。  
目标是把 Workflow 里的 MySQL 协议解析能力下沉为可在纯 C 项目中复用的 `c_mysql_con` 模块。

> 本仓库已在本机 MariaDB（`127.0.0.1:3306`，账号 `jack/switch`）完成连通与 CRUD 测试。

---

## 1. 移植来源与范围

### 来源（参考实现）
- `ref/workflow-master/src/protocol/mysql_stream.c/.h`：MySQL 包流拆包/组包读取（按 packet header + payload）
- `ref/workflow-master/src/protocol/mysql_parser.c/.h`：MySQL 响应包解析（OK/ERR/EOF/Column/Row/ResultSet）
- `ref/workflow-master/src/protocol/mysql_byteorder.c/.h`：MySQL 协议整型编解码/lenenc
- `ref/workflow-master/src/protocol/mysql_types.h`：MySQL 类型与命令/状态定义
- `ref/workflow-master/src/kernel/list.h`：解析器使用的侵入式链表
- 行为参考：`ref/workflow-master/src/protocol/MySQLMessage.cc`（握手包字段、`mysql_native_password` 认证、COM_QUERY 报文格式）
- 接口形态参考：`ref/workflow-master/src/client/WFMySQLConnection.h/.cc`（简化为纯 C 同步接口）

### 本次移植/实现范围
- 保留 Workflow 的 MySQL **协议解析核心（C 代码）**。
- 新增纯 C 连接层：TCP 连接、握手解析、认证、发送命令、接收并解析响应。
- 提供简单易用的 C API（连接/查询/取结果/关闭）。
- 提供本地 MariaDB 集成测试程序。

未移植 Workflow 的 C++ 任务调度/异步网络框架（`WFMySQLTask`/连接池/SSL 握手状态机等），当前模块是同步 C API。

---

## 2. 目录结构

```text
.
├─ CMakeLists.txt
├─ README.md
├─ example/
│  ├─ example_common.h                # 示例公共辅助头文件
│  ├─ 01_connect_and_schema.c         # 连接、PING、建库切库与建表
│  ├─ 02_create_insert.c              # Create：字符串转义、单条/批量插入
│  ├─ 03_read_select.c                # Read：查询、类型提取、过滤与聚合统计
│  ├─ 04_update_and_transaction.c     # Update：条件更新、事务提交与回滚
│  ├─ 05_delete_and_errors.c          # Delete：条件删除与 SQL 错误捕获
│  └─ README.md                       # 示例说明与运行指南
├─ ref/
│  └─ workflow-master/                # 参考源码（未修改）
└─ src/
   ├─ c_mysql_con.h                   # 对外 C API
   ├─ c_mysql_con.c                   # 连接/认证/查询/结果收集与辅助函数实现
   ├─ mysql_stream.c/.h               # 移植自 workflow protocol
   ├─ mysql_parser.c/.h               # 移植自 workflow protocol
   ├─ mysql_byteorder.c/.h            # 移植自 workflow protocol
   ├─ mysql_types.h                   # 移植自 workflow protocol
   ├─ list.h                          # 移植自 workflow kernel（供 parser 使用）
   ├─ sha1.c/.h                       # mysql_native_password 认证所需 SHA1（自包含）
   ├─ sha256.c/.h                     # caching_sha2_password 快速认证所需 SHA256（自包含）
   ├─ main.c                          # demo
   └─ test_mysql_con.c                # MariaDB 连通/CRUD 测试
```

---

## 3. 构建方式（D:\msys64）

项目使用 CMake + GCC（MSYS2 环境）。

### 3.1 在 MSYS2 bash 中构建

```bash
export PATH=/usr/bin:$PATH
cmake -S /d/projects/c_mysql_con -B /d/projects/c_mysql_con/build -G "Unix Makefiles" \
  -DCMAKE_C_COMPILER=/usr/bin/gcc.exe \
  -DCMAKE_MAKE_PROGRAM=/usr/bin/make.exe
cmake --build /d/projects/c_mysql_con/build -j 4
```

### 3.2 产物

- `build/libc_mysql_con_lib.a`：C 静态库
- `build/c_mysql_con_demo.exe`：示例程序
- `build/c_mysql_con_test.exe`：MariaDB 连通测试程序
- `build/example_01_connect_and_schema.exe` ~ `build/example_05_delete_and_errors.exe`：`example/` 下 5 个独立 CRUD 示例程序

> 说明：本机 `D:\msys64` 可用工具为 `D:\msys64\usr\bin\gcc.exe` / `cmake.exe` / `make.exe`。

---

## 4. 快速测试（本地 MariaDB）

已按以下方式验证通过（本机 MariaDB）：

```bash
/d/projects/c_mysql_con/build/c_mysql_con_test.exe "mysql://jack:switch@127.0.0.1:3306/?charset=utf8mb4"
```

测试程序会执行：
- `SELECT VERSION(), CURRENT_USER(), DATABASE()`
- 简单 `SELECT`（含 NULL）
- `CREATE DATABASE IF NOT EXISTS c_mysql_con_test`
- `CREATE/DROP TABLE`、`INSERT`、`SELECT`、`UPDATE`、清理表

---

## 5. API 说明

头文件：`src/c_mysql_con.h`

### 5.1 数据结构

#### `c_mysql_con_t`
连接句柄（不透明结构体），由 `c_mysql_connect()` / `c_mysql_connect_url()` 创建，由 `c_mysql_close()` 释放。

#### `c_mysql_error_t`
错误信息：

```c
typedef struct {
    int  errcode;       // 0=成功；非0=失败（模块/系统/协议错误）
    int  mysql_errno;   // MySQL/MariaDB 服务端错误码（若为错误包）
    char sqlstate[6];   // SQLSTATE（默认 "00000"）
    char errmsg[512];   // 可读错误信息
} c_mysql_error_t;
```

#### `c_mysql_result_t`
查询结果（缓冲式）：

```c
typedef struct {
    c_mysql_col_t  *cols;          // 列元信息数组
    unsigned int    col_count;     // 列数
    c_mysql_cell_t *rows;          // 行数据（row-major）
    unsigned long long row_count;  // 行数

    unsigned long long affected_rows;
    unsigned long long insert_id;
    unsigned int    warnings;
    unsigned int    server_status;
    char           *info;          // OK 包 info（可能为 NULL）

    int has_resultset;             // 1=有结果集；0=OK 无结果集
} c_mysql_result_t;
```

#### `c_mysql_col_t`
列元信息（名称/表名/类型等）：

```c
typedef struct {
    char *name;
    char *db;
    char *table;
    char *org_name;
    char *type;            // 如 LONG / VAR_STRING / DATETIME ...
    unsigned int charsetnr;
    unsigned long length;
    unsigned int flags;
    unsigned char decimals;
} c_mysql_col_t;
```

#### `c_mysql_cell_t`
单元格数据（文本协议，按字符串缓冲返回）：

```c
typedef struct {
    char  *data;    // 字符串数据（以 '\0' 结尾）；NULL 值时为 NULL
    size_t len;     // 数据长度
    int    is_null; // 1=NULL
} c_mysql_cell_t;
```

> 行列访问方式：`rows[r * col_count + c]`

---

### 5.2 函数

#### `int c_mysql_parse_url(...)`
解析 MySQL URL。

```c
int c_mysql_parse_url(const char *url,
                      char *host, size_t host_sz,
                      char *port, size_t port_sz,
                      char *user, size_t user_sz,
                      char *pass, size_t pass_sz,
                      char *db, size_t db_sz,
                      char *charset, size_t charset_sz,
                      char *err, size_t err_sz);
```

- 支持 scheme：`mysql://`、`mariadb://`
- 支持格式：`mysql://user:pass@host:port/dbname?charset=utf8mb4`
- 也支持 `character_set` / `charset` 查询参数
- 返回：`0` 成功，非 `0` 失败（`err` 输出原因）

#### `int c_mysql_connect(...)`
使用参数连接数据库。

```c
int c_mysql_connect(c_mysql_con_t **out, const char *host, const char *port,
                    const char *user, const char *password, const char *db,
                    const char *charset, c_mysql_error_t *err);
```

- `charset` 可传 `NULL`（默认 `utf8mb4`）
- 返回：`0` 成功，非 `0` 失败
- 成功时 `*out` 为有效连接句柄

#### `int c_mysql_connect_url(...)`
使用 URL 连接（内部先 `parse_url` 再 `connect`）。

```c
int c_mysql_connect_url(c_mysql_con_t **out, const char *url, c_mysql_error_t *err);
```

#### `int c_mysql_query(...)` / `int c_mysql_query_len(...)`
执行单条 SQL（COM_QUERY）并缓冲结果。

```c
int c_mysql_query(c_mysql_con_t *conn, const char *sql, c_mysql_result_t *res, c_mysql_error_t *err);
int c_mysql_query_len(c_mysql_con_t *conn, const char *sql, size_t sql_len,
                      c_mysql_result_t *res, c_mysql_error_t *err);
```

- 支持有结果集查询（`SELECT/SHOW/...`）和无结果集命令（`INSERT/UPDATE/CREATE/...`）
- `res` 可传 `NULL`（若不关心结果集），内部也会自动清零
- 返回：`0` 成功，非 `0` 失败（网络错误/协议错误/SQL 错误包）

#### `int c_mysql_exec(...)`
执行无需返回行数据的写操作（`INSERT/UPDATE/DELETE/DDL`），直接输出受影响行数和自增主键 ID。

```c
int c_mysql_exec(c_mysql_con_t *conn, const char *sql,
                 unsigned long long *affected_rows,
                 unsigned long long *insert_id,
                 c_mysql_error_t *err);
```

#### 连接管理与事务辅助 API

```c
int c_mysql_ping(c_mysql_con_t *conn, c_mysql_error_t *err);                   // 发送 COM_PING
int c_mysql_select_db(c_mysql_con_t *conn, const char *db, c_mysql_error_t *err); // 发送 COM_INIT_DB 切换库
int c_mysql_begin(c_mysql_con_t *conn, c_mysql_error_t *err);                  // START TRANSACTION
int c_mysql_commit(c_mysql_con_t *conn, c_mysql_error_t *err);                 // COMMIT
int c_mysql_rollback(c_mysql_con_t *conn, c_mysql_error_t *err);               // ROLLBACK
const char *c_mysql_server_version(const c_mysql_con_t *conn);                 // 获取服务端版本号
```

#### SQL 字符串转义与结果集读取辅助 API

```c
// 转义特殊字符（' " \ \0 \n \r \x1a），dst_sz 至少为 src_len * 2 + 1；空间不足返回 (size_t)-1
size_t c_mysql_escape_string(char *dst, size_t dst_sz, const char *src, size_t src_len);

// 按行列安全读取单元格及类型转换
const c_mysql_cell_t *c_mysql_result_cell(const c_mysql_result_t *res, unsigned long long row, unsigned int col);
int c_mysql_result_find_col(const c_mysql_result_t *res, const char *col_name);
const char *c_mysql_result_get_str(const c_mysql_result_t *res, unsigned long long row, unsigned int col, const char *default_val);
long long c_mysql_result_get_int64(const c_mysql_result_t *res, unsigned long long row, unsigned int col, long long default_val);
double c_mysql_result_get_double(const c_mysql_result_t *res, unsigned long long row, unsigned int col, double default_val);
```

#### `void c_mysql_result_free(...)`
释放 `c_mysql_query()` 填充的结果内容（可重复安全调用于已清零结构）。

#### `void c_mysql_close(...)`
关闭连接并释放句柄（会尽力发送 `COM_QUIT`）。

#### `int c_mysql_is_connected(...)`
返回非 0 表示当前句柄处于已连接状态。

#### `const char *c_mysql_error_message(const c_mysql_error_t *err)`
返回可读错误消息（便于日志输出）。

---

## 6. 使用示例

完整分步示例程序（连接建表、插入、查询、更新与事务、删除与错误处理）已拆分为 5 个独立程序放在 [`example/`](example/README.md) 目录：

```bash
/d/projects/c_mysql_con/build/example_01_connect_and_schema.exe
/d/projects/c_mysql_con/build/example_02_create_insert.exe
/d/projects/c_mysql_con/build/example_03_read_select.exe
/d/projects/c_mysql_con/build/example_04_update_and_transaction.exe
/d/projects/c_mysql_con/build/example_05_delete_and_errors.exe
```

最小化查询示例：

```c
#include "c_mysql_con.h"
#include <stdio.h>
#include <string.h>

int main(void) {
    c_mysql_con_t *conn = NULL;
    c_mysql_error_t err;
    c_mysql_result_t res;
    memset(&err, 0, sizeof(err));
    memset(&res, 0, sizeof(res));

    const char *url = "mysql://jack:switch@127.0.0.1:3306/?charset=utf8mb4";
    if (c_mysql_connect_url(&conn, url, &err) != 0) {
        fprintf(stderr, "connect failed: %s (%d/%s)\n", err.errmsg, err.mysql_errno, err.sqlstate);
        return 1;
    }

    if (c_mysql_query(conn, "SELECT VERSION(), CURRENT_USER()", &res, &err) != 0) {
        fprintf(stderr, "query failed: %s (%d/%s)\n", err.errmsg, err.mysql_errno, err.sqlstate);
        c_mysql_close(conn);
        return 1;
    }

    if (res.has_resultset) {
        for (unsigned long long r = 0; r < res.row_count; r++) {
            for (unsigned int c = 0; c < res.col_count; c++) {
                c_mysql_cell_t *cell = &res.rows[r * res.col_count + c];
                printf("%s%s", c ? "\t" : "", cell->is_null ? "NULL" : cell->data);
            }
            printf("\n");
        }
    }

    c_mysql_result_free(&res);
    c_mysql_close(conn);
    return 0;
}
```

---

## 7. 实现说明（关键点）

### 7.1 协议层（移植自 workflow）
- `mysql_stream` 负责按 MySQL 包头（3 字节长度 + 1 字节 seq）拼接 payload，支持分片接收。
- `mysql_parser` 负责解析响应状态机：
  - OK 包（affected_rows / insert_id / status / warnings / info）
  - ERR 包（errno / sqlstate / message）
  - 结果集（列数 -> 列定义 -> 行数据 -> EOF）
- `mysql_byteorder` 提供 little-endian/lenenc 编解码工具。

### 7.2 连接与认证（C 实现）
- 使用 TCP 连接 MariaDB/MySQL（Windows 下 Winsock，非 Windows 下 POSIX socket）。
- 读取握手包并解析：协议版本、capability flags、auth plugin、20-byte scramble。
- 发送 Protocol 41 Handshake Response：
  - 默认字符集（`utf8mb4`）
  - 支持 `CLIENT_PLUGIN_AUTH` / `CLIENT_SECURE_CONNECTION` / `CLIENT_MULTI_*`
- 认证算法：`mysql_native_password`
  - `SHA1(password) XOR SHA1(seed + SHA1(SHA1(password)))`
  - SHA1 使用仓库内自包含实现（`src/sha1.c`），避免外部依赖
- 支持 AuthSwitch 到 `mysql_native_password`（基础场景）

### 7.3 查询与结果收集
- 发送 `COM_QUERY`（`0x03 + SQL`）报文。
- 循环读取 socket 数据，喂给 `mysql_stream`/`mysql_parser`，直到解析器返回完整响应。
- 将 parser 中的结果集转换为 C 结构（列元信息 + 行数据拷贝），便于上层使用后释放。

---

## 8. 限制与后续可扩展

当前版本是最小可用移植（已满足本地 MariaDB 连通与基础 SQL 验证），仍有边界：

- 仅同步阻塞 API（无异步/回调/连接池）
- 仅支持 `mysql_native_password`（含切换到该插件）；不支持 `caching_sha2_password` / ed25519 / TLS
- `c_mysql_query()` 当前按单结果集收集（单语句场景够用；多语句多结果集可继续扩展）
- 结果数据按文本协议字符串返回（未做类型自动转换）
- 未实现 prepared statement、事务封装、超时/重连策略

可继续扩展方向：
- 支持多结果集遍历 API
- 支持更多认证插件与 TLS
- 增加超时、连接参数选项、自动重连
- 增加更完整的单元测试/错误注入测试

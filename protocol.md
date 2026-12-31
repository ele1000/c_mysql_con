# MySQL / MariaDB 通信协议文档（面向本项目实现）

> 本文档描述 MySQL / MariaDB 客户端-服务端通信协议中与本项目（`c_mysql_con`）相关的报文格式与数据结构字段含义。  
> 目标读者：需要阅读/维护本仓库协议解析与连接实现的开发者。  
> 本文基于 MySQL 经典协议（MySQL Protocol / Client-Server Protocol）整理，并结合 MariaDB 兼容行为与本项目代码（`src/`、`headeronly/c_mysql_con.h`）的实际实现范围说明。

---

## 1. 概述

### 1.1 协议范围
- **传输方式**：TCP（本项目使用阻塞 socket）。
- **协议族**：MySQL 经典文本协议（非 X Protocol / MySQLx）。
- **连接阶段**：服务端握手（HandshakeV10）→ 客户端认证响应（HandshakeResponse41）→ 认证交换/结果（OK/ERR/AuthSwitch/AuthMoreData）。
- **命令阶段**：本项目实现了 `COM_QUERY`、`COM_PING`、`COM_INIT_DB`、`COM_QUIT`（关闭时发送）。
- **结果解析**：OK/ERR/EOF（兼容旧包）、结果集（列定义 + 行数据 + 结束包）。

### 1.2 本项目对应源码
- 协议包流拆包：`src/mysql_stream.c/.h`（`mysql_stream_t`）
- 协议报文解析：`src/mysql_parser.c/.h`（`mysql_parser_t`、`mysql_field_t`、`__mysql_result_set`）
- 基础编解码：`src/mysql_byteorder.c/.h`（lenenc-int/lenenc-str、定长整数）
- 类型/命令常量：`src/mysql_types.h`
- 连接/认证/命令发送/结果收集：`src/c_mysql_con.c`、`src/c_mysql_con.h`

### 1.3 兼容性说明（本项目覆盖的子集）
- 支持协议版本：Handshake `protocol_version == 10`。
- 支持认证插件：
  - `mysql_native_password`（默认/切换后支持，20 字节响应）
  - `caching_sha2_password` **快速认证路径**（Fast Auth：`AuthMoreData(0x01,0x03)` 后返回 OK；本实现未实现 TLS 全量认证/非快速路径 RSA 密码交换）
- 支持字符集：`utf8mb4`（默认，`45`）、`utf8`（`33`）、`binary`（`63`）。
- 结果集为**缓冲式**读取（一次命令读取完整响应后转换为 `c_mysql_result_t`）。
- 当前主要面向单结果集命令（常见 CRUD/DDL/`SELECT`）；多结果集游标/流式读取未暴露为高级 API。

---

## 2. 基础数据类型与编码

MySQL 协议为**小端（Little-Endian）**字节序（本项目在小端平台直接内存拷贝；头文件中也包含大端分支实现）。

### 2.1 定长整数（Little-Endian）

| 类型 | 长度 | 本项目读取/写入函数 | 说明 |
|---|---:|---|---|
| `int<1>` | 1 | 直接字节访问 | 无符号 1 字节整数 |
| `int<2>` | 2 | `uint2korr` / `int2store` | 无符号 16 位 |
| `int<3>` | 3 | `uint3korr` / `int3store` | 无符号 24 位（包长度字段使用） |
| `int<4>` | 4 | `uint4korr` / `int4store` | 无符号 32 位 |
| `int<6>` | 6 | （协议中可见） | 本项目未单独封装 |
| `int<8>` | 8 | `uint8korr` / `int8store` | 无符号 64 位 |

> `mysql_byteorder.c` 中 `uint*korr` 表示“从字节流读取 k 字节整数”，`int*kstore` 表示“将整数写入字节流”。

### 2.2 Length-Encoded Integer（lenenc-int，长度编码整数）

用于表示可变长度整数（如列数、受影响行数、字符串长度等）。

| 首字节 | 含义 | 总长度 | 值范围/说明 |
|---:|---|---:|---|
| `0x00` ~ `0xFA` (`0`~`250`) | 1 字节整数 | 1 | 直接表示数值 |
| `0xFC` | 后续 2 字节整数 | 3 | `251` ~ `65535` |
| `0xFD` | 后续 3 字节整数 | 4 | `65536` ~ `16777215` |
| `0xFE` | 后续 8 字节整数 | 9 | `16777216` ~ `2^64-1`（注意：报文首字节为 `0xFE` 时需结合上下文区分 EOF 包） |
| `0xFB` | NULL（特定场景） | 1 | 在结果行中表示 `NULL`；在长度解码函数中本项目返回 `~0ULL` 作为特殊标记 |
| `0xFF` | ERR 包首字节（上下文相关） | 1 | 本项目 `decode_length_safe()` 遇到 `0xFF` 返回 `-1` |

本项目实现（`src/mysql_byteorder.c`）：
- `decode_length_safe(unsigned long long *res, const unsigned char **pos, const unsigned char *end)`  
  - 返回 `1`：成功；`0`：缓冲区不足；`-1`：非法/遇到 `0xFF`。
  - 当首字节为 `0xFB` 时，`*res = ~0ULL`（调用方按协议语义解释为 NULL 或特殊值）。
- `get_length_size(num)`：返回编码该整数所需字节数（1/3/4/9）。

### 2.3 Length-Encoded String（lenenc-str）

格式：`lenenc-int(length) + string bytes`。

- 先用 lenenc-int 读取字符串长度 `N`，再读取 `N` 字节内容。
- 若长度为 `NULL`（`0xFB`），表示该字符串为 SQL `NULL`（结果行中常见）。

本项目实现：
- `decode_string(const unsigned char **str, unsigned long long *len, const unsigned char **pos, const unsigned char *end)`  
  - 成功时 `*str` 指向字符串起始位置（**不保证 NUL 结尾**），`*len` 为长度。
  - 对 `len == ~0ULL`（NULL 标记）会把长度规范为 `0`，并让 `*str` 指向当前位置（调用方通常需结合原始字节判断 NULL；行解析里单独处理了 `0xFB`）。

### 2.4 其他字符串形式

| 形式 | 说明 | 本项目使用场景 |
|---|---|---|
| NUL-terminated string | 以 `0x00` 结尾 | 握手包中的 `server_version`、`auth_plugin_name`；HandshakeResponse 中的 `username`、`database` |
| Fixed-length string | 固定长度字节序列 | 握手包 scramble、保留字节 |
| Rest-of-packet string | 从当前位置到包尾 | ERR 包错误消息（部分场景）、OK 包 info |

---

## 3. MySQL Packet（传输层包）格式

MySQL 协议在 TCP 字节流上按“包（packet）”传输。每个包由 4 字节包头 + 包体组成。

### 3.1 包头（4 字节）

| 偏移 | 长度 | 字段 | 类型 | 含义 |
|---:|---:|---|---|---|
| 0 | 3 | `payload_length` | `int<3>`（小端） | 包体长度（不含 4 字节包头），最大 `0xFFFFFF`（16,777,215） |
| 3 | 1 | `sequence_id` | `int<1>` | 包序号。一个命令/响应序列内从 0 开始递增（每发/收一个包 +1，按连接方向序列维护） |

### 3.2 包体（payload）

- 长度由 `payload_length` 指定。
- 内容是某个具体协议报文（握手包、命令包、OK/ERR/结果集包等）。

### 3.3 大包拆分（`0xFFFFFF`）

当 payload 长度 >= `0xFFFFFF`（16MB-1）时：
1. 先发送一个 `payload_length = 0xFFFFFF` 的包（满载）。
2. 继续发送后续包，`sequence_id` 递增。
3. 若实际长度恰好是 `0xFFFFFF` 的整数倍，末尾必须追加一个 `payload_length = 0` 的空包。

本项目实现：
- 发送：`c_mysql_send_packet()` 按 16MB 分片，且处理“恰好整数倍”时补空包。
- 接收/拆包：`mysql_stream.c` 按包头读取 payload；当收到的包长度不是 `0xFFFFFF` 时认为当前逻辑包接收完成（`__mysql_stream_write_payload()` 返回 1）。  
  > 注意：`mysql_stream` 将“一个物理包”读完即返回完成；对于超大 payload 的多物理包拼接语义，当前实现按流缓冲累积（与 Workflow 原实现一致）。

### 3.4 本项目数据结构：`mysql_stream_t`（`src/mysql_stream.h`）

用于从 TCP 字节流中按 MySQL 包边界组装 payload。

| 字段 | 类型 | 含义 |
|---|---|---|
| `head[4]` | `unsigned char[4]` | 当前包头缓冲（3 字节长度 + 1 字节序号） |
| `head_left` | `unsigned char` | 包头尚未收齐的字节数（初始 4） |
| `sequence_id` | `unsigned char` | 最近一次解析到的包序号 |
| `payload_length` | `int` | 当前物理包 payload 长度（由包头解出） |
| `payload_left` | `int` | 当前物理包剩余未读 payload 字节数 |
| `buf` | `void *` | 组装后的 payload 缓冲区（可动态扩容） |
| `length` | `size_t` | 已写入 `buf` 的 payload 总字节数 |
| `bufsize` | `size_t` | `buf` 容量 |
| `write` | 函数指针 | 当前写入状态机函数（读头/读体） |

关键行为：
- `mysql_stream_init()`：初始化状态（等待包头）。
- `mysql_stream_write()`：喂入一段 TCP 数据，内部状态机消费；返回 `>0` 表示一个包体接收完成。
- `mysql_stream_get_buf()`：获取当前已组装 payload 指针与长度。
- `c_mysql_read_payload()`（`c_mysql_con.c`）会**接管** `stream.buf` 所有权以避免额外拷贝。

---

## 4. 连接阶段（Connection Phase）

### 4.1 Phase 1：服务端初始握手包（HandshakeV10）

服务端在 TCP 建连后首先发送 HandshakeV10（payload 首字节通常为 `0x0a`）。

| 字段 | 类型 | 含义 |
|---|---|---|
| `protocol_version` | `int<1>` | 协议版本，`10` 表示 HandshakeV10 |
| `server_version` | `string[NUL]` | 服务端版本字符串（如 `8.0.x` / `12.3.4-MariaDB`） |
| `connection_id` | `int<4>` | 服务端连接线程/连接 ID |
| `auth_plugin_data_part_1` | `string[8]` | 认证 scramble 前 8 字节 |
| `filler` | `int<1>` | 固定 `0x00` |
| `capability_flags_1` | `int<2>` | 能力标志低 16 位 |
| `character_set` | `int<1>` | 服务端默认字符集编号 |
| `status_flags` | `int<2>` | 服务端状态标志 |
| `capability_flags_2` | `int<2>` | 能力标志高 16 位 |
| `auth_plugin_data_len` | `int<1>` | 若支持 `CLIENT_PLUGIN_AUTH` 则为 auth 插件数据长度；否则为 `0x00`（兼容字段） |
| `reserved` | `string[10]` | 保留字节（全 0） |
| `auth_plugin_data_part_2` | `string[$len]` | scramble 后半部分（通常 12~13 字节，含末尾 NUL；总 scramble 常见 20 字节） |
| `auth_plugin_name` | `string[NUL]`（可选） | 认证插件名（如 `mysql_native_password` / `caching_sha2_password`），当 `CLIENT_PLUGIN_AUTH` 置位时存在 |

本项目解析要点（`c_mysql_parse_handshake()`）：
- 若首字节是 `0xFF`，按 ERR 包解析并返回错误。
- 保存 20 字节 scramble（`seed_out[20] = part1(8) + part2(12)`）。
- 拼接 32 位 capability flags：`(cap_high << 16) | cap_low`。
- 记录 `server_version`、`charset`、`status_flags`、`auth_plugin_name`（无插件名时默认 `mysql_native_password`）。

### 4.2 Phase 2：客户端认证响应（HandshakeResponse41）

本项目发送的是 HandshakeResponse41（协议 4.1+）格式。

| 字段 | 类型 | 条件/说明 |
|---|---|---|
| `client_flag` | `int<4>` | 客户端能力标志（本项目会按服务端能力做裁剪） |
| `max_packet_size` | `int<4>` | 客户端最大包大小（本项目固定 `0x01000000` = 16MB） |
| `character_set` | `int<1>` | 客户端字符集（`utf8mb4/utf8/binary`） |
| `filler` | `string[23]` | 保留填充，全 0 |
| `username` | `string[NUL]` | 登录用户名 |
| `auth_response` | `lenenc-str` 或特定格式 | 认证响应数据（取决于能力位/插件） |
| `database` | `string[NUL]` | 若设置 `CLIENT_CONNECT_WITH_DB` 且提供了 db 名则发送 |
| `client_plugin_name` | `string[NUL]` | 若设置 `CLIENT_PLUGIN_AUTH` 则发送插件名 |
| 其他属性 | 连接属性等 | 本项目未发送（未置 `CLIENT_CONNECT_ATTRS`） |

本项目构造逻辑（`c_mysql_connect()`）：
- 基础能力位：`CLIENT_LONG_PASSWORD | CLIENT_LONG_FLAG | CLIENT_PROTOCOL_41 | CLIENT_SECURE_CONNECTION | CLIENT_MULTI_RESULTS | CLIENT_MULTI_STATEMENTS | CLIENT_PS_MULTI_RESULTS | CLIENT_PLUGIN_AUTH`
- 若提供了数据库名则加 `CLIENT_CONNECT_WITH_DB`。
- 最终 `client_flag &= server_capabilities`（只使用服务端声明支持的能力）。
- `auth_response`：
  - 若 `CLIENT_PLUGIN_AUTH`：发送 `lenenc-int(auth_len) + auth_data`
  - 若 `CLIENT_SECURE_CONNECTION`（旧风格）：发送 `1 字节长度 + auth_data`
  - 否则：发送 NUL 结尾 auth 字符串（兼容旧协议）
- 仅当密码非空时生成认证数据；空密码发送长度为 0 的认证响应。

### 4.3 认证数据计算（本项目实现）

#### 4.3.1 `mysql_native_password`（20 字节）

输入：明文密码 `password`、服务端 20 字节 scramble `seed`。

算法（MySQL Native Password）：
1. `stage1 = SHA1(password)`
2. `stage2 = SHA1(stage1)`
3. `stage3 = SHA1(seed(20) + stage2(20))`
4. `auth_response[i] = stage1[i] XOR stage3[i]`（20 字节）

本项目函数：`c_mysql_native_password_auth()`（`src/c_mysql_con.c`，依赖 `src/sha1.c`）。

#### 4.3.2 `caching_sha2_password`（Fast Auth 路径，32 字节）

输入：明文密码 `password`、服务端 20 字节 scramble `seed`。

算法（用于 fast auth / scramble 响应）：
1. `stage1 = SHA256(password)`
2. `stage2 = SHA256(stage1)`
3. `stage3 = SHA256(stage2(32) + seed(20))`（注意顺序）
4. `auth_response[i] = stage1[i] XOR stage3[i]`（32 字节）

本项目函数：`c_mysql_caching_sha2_auth()`（依赖 `src/sha256.c`）。

> 安全/兼容性说明：本项目仅处理 `caching_sha2_password` 的快速认证成功分支（`0x01 0x03` 后跟 OK）。若服务端要求执行完整认证（如非 TLS 下的 RSA 公钥加密密码等），本实现会报错返回，不会自动降级到不安全明文传输。

### 4.4 认证交换报文（AuthMoreData / AuthSwitchRequest）

#### 4.4.1 AuthMoreData（`0x01`）

| 字段 | 类型 | 含义 |
|---|---|---|
| `header` | `int<1>` | 固定 `0x01` |
| `status` / plugin data | `bytes...` | 插件自定义数据 |

本项目对 `caching_sha2_password` 的处理：
- 当收到 `0x01 0x03`（2 字节）时，视为 Fast Auth 成功继续标志，然后继续读取下一个包（通常是 OK）。

#### 4.4.2 AuthSwitchRequest（`0xFE`，认证阶段上下文）

在认证阶段，首字节 `0xFE` 且不是 EOF 结束语义时，通常表示 AuthSwitchRequest。

| 字段 | 类型 | 含义 |
|---|---|---|
| `header` | `int<1>` | `0xFE` |
| `plugin_name` | `string[NUL]` | 服务端要求切换到的认证插件名 |
| `auth_plugin_data` | `string[EOF]` | 新 scramble/插件数据（通常 20 字节，可能含结尾 NUL） |

本项目处理（`c_mysql_connect()`）：
- 解析插件名与新的 scramble（最多取 20 字节）。
- 根据新插件名重新计算 `mysql_native_password` 或 `caching_sha2_password` 响应。
- 将响应作为新包发送（`seqid` 由连接当前序号维护）。
- 继续等待后续 AuthMoreData / OK / ERR。

### 4.5 认证结果：OK / ERR

- `0x00`：OK Packet（认证成功，进入命令阶段）。
- `0xFF`：ERR Packet（认证失败或协议错误）。

（字段含义见第 5 节。）

---

## 5. 通用响应报文

### 5.1 OK Packet（`0x00`）

OK 包用于表示命令成功（无结果集）或认证成功。

| 字段 | 类型 | 条件 | 含义 |
|---|---|---|---|
| `header` | `int<1>` | 固定 | `0x00`（OK） |
| `affected_rows` | `lenenc-int` | 必选 | 受影响行数 |
| `last_insert_id` | `lenenc-int` | 必选 | 自增插入 ID（无则通常为 0） |
| `status_flags` | `int<2>` | `CLIENT_PROTOCOL_41`（本项目总是使用） | 服务器状态标志 |
| `warnings` | `int<2>` | `CLIENT_PROTOCOL_41` | 警告数量 |
| `info` | `lenenc-str` / `string[EOF]` | 可选（本项目按剩余字节解析） | 人类可读状态信息（如 `Rows matched: ...`） |
| `session_state_changes` | `lenenc-str` 等 | `SERVER_SESSION_STATE_CHANGED` | 会话状态变更信息（本项目仅做跳过/兼容处理） |

本项目解析（`parse_ok_packet()`）：
- 读取 `affected_rows`、`insert_id`（`~0ULL` 会被规范为 0）。
- 读取 `status_flags`、`warning_count`。
- 若还有剩余字节，尝试读取 `info` 字符串；若设置了 `MYSQL_SERVER_SESSION_STATE_CHANGED`，再跳过一段 session state 数据（兼容）。
- 将解析结果保存为 `__mysql_result_set`（`type = MYSQL_PACKET_OK`）并挂入 `parser->result_set_list`。
- 若 `status_flags & SERVER_MORE_RESULTS_EXIST`，继续解析后续结果。

### 5.2 ERR Packet（`0xFF`）

ERR 包用于表示命令失败或协议错误。

| 字段 | 类型 | 条件 | 含义 |
|---|---|---|---|
| `header` | `int<1>` | 固定 | `0xFF` |
| `error_code` | `int<2>` | 必选 | MySQL/MariaDB 错误码（如 `1062`、`1146`） |
| `sql_state_marker` | `string[1]` | `CLIENT_PROTOCOL_41` | 固定 `'#'` |
| `sql_state` | `string[5]` | `CLIENT_PROTOCOL_41` | SQLSTATE（如 `23000`、`42S02`、`HY000`） |
| `error_message` | `string[EOF]` | 必选 | 错误文本信息 |

本项目解析（`parse_error_packet()`）：
- 保存 `parser->error`（错误码）、`net_state_offset`（SQLSTATE 偏移）、`err_msg_offset/err_msg_len`。
- 若未按 `# + SQLSTATE` 形式出现（兼容旧格式），SQLSTATE/消息按默认/剩余数据处理。
- `c_mysql_error_t` 映射：
  - `mysql_errno` = 服务端错误码
  - `sqlstate` = 5 字符 SQLSTATE（无则默认 `00000`/`HY000` 视场景）
  - `errmsg` = 错误消息

### 5.3 EOF Packet（`0xFE`，旧协议语境）

在旧的文本结果集中，EOF 包用于分隔列定义与行数据，以及标记结果集结束（具体是否使用受 `CLIENT_DEPRECATE_EOF` 等影响）。本项目解析器兼容 EOF 包。

| 字段 | 类型 | 含义 |
|---|---|---|
| `header` | `int<1>` | `0xFE` |
| `warnings` | `int<2>` | 警告数 |
| `status_flags` | `int<2>` | 服务器状态标志（如 `SERVER_MORE_RESULTS_EXIST`） |

本项目行为：
- 列定义后的 EOF：`parse_field_eof_packet()` 记录 `rows_begin_offset`，进入行解析。
- 行数据后的 EOF：`parse_eof_packet()` 记录结束位置；若有更多结果则回到 `parse_base_packet()`，否则解析完成。

> 注意：`0xFE` 在不同上下文可能表示 EOF 包、AuthSwitchRequest，或 lenenc-int 的 8 字节整数前缀。解析时必须结合“当前所处阶段/包长度/位置”判断。本项目在连接阶段和结果集阶段分别处理。

### 5.4 LOCAL INFILE 包（`0xFB`，首字节语境）

当服务器请求客户端发送本地文件时，可能返回 `0xFB` 开头的 LOCAL INFILE 报文（后跟文件名等信息）。本项目解析器识别该类型并保存文件名偏移/长度：

| 字段 | 类型 | 含义 |
|---|---|---|
| `header` | `int<1>` | `0xFB` |
| `filename` | `string[EOF]` | 服务器请求读取的本地文件名 |

本项目数据结构字段：
- `parser->local_inline_offset` / `parser->local_inline_length`
- `mysql_parser_get_local_inline()` 可取出文件名指针与长度。

> 本项目连接层未实现自动 `LOCAL INFILE` 文件上传流程；该能力属于协议识别/兼容层。

---

## 6. 命令阶段（Command Phase）

命令包通常格式为：`command_type(int<1>) + command_args...`

### 6.1 本项目使用的命令

| 命令名 | 值 | 请求格式（payload） | 响应 | 本项目函数 |
|---|---:|---|---|---|
| `COM_QUIT` | `0x01` | `01` | 无（连接关闭） | `c_mysql_close()` 内部发送 |
| `COM_INIT_DB` | `0x02` | `02` + `database_name`（字符串到包尾） | OK / ERR | `c_mysql_select_db()` |
| `COM_QUERY` | `0x03` | `03` + `SQL 文本`（到包尾，不含结尾 NUL） | OK / ERR / 结果集 | `c_mysql_query()` / `c_mysql_query_len()` |
| `COM_PING` | `0x0E` | `0E` | OK / ERR | `c_mysql_ping()` |

### 6.2 COM_QUERY 请求

| 字段 | 类型 | 含义 |
|---|---|---|
| `command` | `int<1>` | `0x03`（`COM_QUERY`） |
| `query` | `string[EOF]` | SQL 语句文本（UTF-8/连接字符集编码），长度为包体剩余字节数 |

本项目实现：`c_mysql_exec_sql()` / `c_mysql_query_len()` 会构造 `1 + sql_len` 的 payload，首字节写 `MYSQL_COM_QUERY`，随后拷贝 SQL 字节。

---

## 7. 文本结果集（Text Resultset）

当 `COM_QUERY` 执行返回行数据时，服务器返回结果集。典型结构如下：

1. **ColumnCount 包**（lenenc-int）
2. **Column Definition 包**（每列一个，Protocol::ColumnDefinition41）
3. **EOF 包**（旧协议）或 OK 包（`CLIENT_DEPRECATE_EOF` 场景）
4. **Row 包**（0 个或多个，ProtocolText::ResultsetRow）
5. **结束包**：EOF 包或 OK 包（带状态标志，可能指示更多结果集）

本项目解析器（`mysql_parser.c`）按状态机处理该序列。

### 7.1 ColumnCount 包

| 字段 | 类型 | 含义 |
|---|---|---|
| `field_count` | `lenenc-int` | 结果集列数；若为 `0` 且上下文表示 OK 则按 OK 处理（本项目在解析逻辑中兼容） |

本项目：`parse_field_count()` 读取列数；若非 0，则创建 `__mysql_result_set`（`type = MYSQL_PACKET_GET_RESULT`）并准备接收列定义。

### 7.2 列定义包（Column Definition / Field Packet，Protocol 4.1）

本项目按 COM_QUERY 场景解析（也兼容 COM_FIELD_LIST 的默认值字段分支）。

| 字段 | 类型 | 含义 | 本项目 `mysql_field_t` 字段 |
|---|---|---|---|
| `catalog` | `lenenc-str` | 目录名，通常为 `"def"` | `catalog_offset` / `catalog_length` |
| `schema` | `lenenc-str` | 数据库名（schema） | `db_offset` / `db_length` |
| `table` | `lenenc-str` | 虚拟表名（别名） | `table_offset` / `table_length` |
| `org_table` | `lenenc-str` | 物理表名 | `org_table_offset` / `org_table_length` |
| `name` | `lenenc-str` | 虚拟列名（别名） | `name_offset` / `name_length` |
| `org_name` | `lenenc-str` | 物理列名 | `org_name_offset` / `org_name_length` |
| `length_of_fixed_length_fields` | `lenenc-int` | 后续固定字段长度（通常 `0x0c`） | （解析时跳过） |
| `character_set` | `int<2>` | 字符集/校对编号（charsetnr/collation id） | `charsetnr` |
| `column_length` | `int<4>` | 列最大显示/存储长度（协议定义值） | `length` |
| `column_type` | `int<1>` | 列类型（见 `mysql_types.h`） | `data_type` |
| `flags` | `int<2>` | 列标志位（如 NOT_NULL/PRI_KEY 等） | `flags` |
| `decimals` | `int<1>` | 小数位数/精度信息 | `decimals` |
| `filler` | `int<2>` | 保留（通常 `0x00 0x00`） | （解析时跳过） |
| `default_values` | `lenenc-str` | 仅 `COM_FIELD_LIST` 场景可能出现 | `def_offset` / `def_length` |

本项目说明：
- `mysql_field_t` 保存的是**相对于原始包缓冲区的偏移量和长度**，不复制字符串内容（减少解析时分配/拷贝）。
- `src/c_mysql_con.c` 在 `c_mysql_fill_result()` 中会把这些偏移转换为 NUL 结尾的 C 字符串（`c_mysql_col_t`）。

### 7.3 行数据包（ResultsetRow，文本协议）

每一行是一个包，包含 `column_count` 个列值，按列顺序排列：

| 列值编码 | 含义 |
|---|---|
| `0xFB` | `NULL` |
| `lenenc-str` | 非 NULL 值（文本协议中数值/时间等也以字符串形式返回） |

本项目解析（`parse_row_packet()`）：
- 若首字节是 `0xFF`：切换到 ERR 包解析。
- 若首字节是 `0xFE`：切换到 EOF 包解析，并记录 `rows_end_offset`。
- 否则按列循环读取：遇 `0xFB` 视为 NULL；否则读取一个 lenenc-string。
- 每成功解析完一行，`row_count++`，并移动 `parser->offset`。

### 7.4 结果集结束与多结果集

- 结束包（EOF/OK）中的 `status_flags` 若包含 `SERVER_MORE_RESULTS_EXIST (0x0008)`，表示后面还有结果集。
- 本项目解析器会在该标志存在时回到 `parse_base_packet()` 继续解析。
- `c_mysql_fill_result()` 当前从 `mysql_result_set_cursor` 取**第一个**结果集填充到 `c_mysql_result_t`（简化 API）；如需完整多结果集支持，可在此基础上扩展。

---

## 8. 本项目核心 C 数据结构与字段含义

### 8.1 连接句柄：`struct c_mysql_con`（`src/c_mysql_con.c`，不透明）

| 字段 | 类型 | 含义 |
|---|---|---|
| `fd` | `c_mysql_socket_t` | TCP socket（Windows 为 `SOCKET`，POSIX 为 `int`） |
| `connected` | `int` | 是否已连接并完成认证（1=是） |
| `seqid` | `uint8_t` | 下一个要使用的包序号（发送/接收后维护） |
| `capability_flags` | `uint32_t` | 握手阶段记录的服务端能力标志 |
| `charset_name[32]` | `char[]` | 连接使用的字符集名称（如 `utf8mb4`） |
| `server_version[128]` | `char[]` | 服务端版本字符串（握手包解析得到） |

### 8.2 错误信息：`c_mysql_error_t`（`src/c_mysql_con.h`）

| 字段 | 类型 | 含义 |
|---|---|---|
| `errcode` | `int` | 本地/调用层错误码（`0` 成功；非 0 失败；网络/协议/参数错误多用 `-1/-2`） |
| `mysql_errno` | `int` | MySQL/MariaDB 服务端错误码（来自 ERR 包）；无则为 0 |
| `sqlstate[6]` | `char[6]` | SQLSTATE（5 字符 + `\0`），无则常为 `"00000"` 或 `"HY000"` |
| `errmsg[512]` | `char[512]` | 人类可读错误消息（系统错误/协议错误/服务端错误文本） |

辅助函数：`c_mysql_error_message()` 返回 `errmsg`。

### 8.3 结果集容器：`c_mysql_result_t`（`src/c_mysql_con.h`）

| 字段 | 类型 | 含义 |
|---|---|---|
| `cols` | `c_mysql_col_t *` | 列定义数组（长度 `col_count`） |
| `col_count` | `unsigned int` | 列数 |
| `rows` | `c_mysql_cell_t *` | 行数据数组，**行主序**展开：`rows[r * col_count + c]` |
| `row_count` | `unsigned long long` | 行数 |
| `affected_rows` | `unsigned long long` | 受影响行数（OK 包或结果集元信息） |
| `insert_id` | `unsigned long long` | 最后插入 ID |
| `warnings` | `unsigned int` | 警告数 |
| `server_status` | `unsigned int` | 服务端状态标志（如是否在事务中等，按位含义见协议状态标志） |
| `info` | `char *` | OK 包 info 文本（可能为 NULL） |
| `has_resultset` | `int` | 是否为结果集响应（`1`=有列/行数据；`0`=OK 类无结果集响应） |

相关辅助函数：
- `c_mysql_result_cell()`：按行列取单元格指针
- `c_mysql_result_find_col()`：按列名查列索引
- `c_mysql_result_get_str/int64/double()`：按行列取值并做类型转换
- `c_mysql_result_free()`：释放内部内存并清零结构

### 8.4 列定义：`c_mysql_col_t`（`src/c_mysql_con.h`）

| 字段 | 类型 | 含义（对应协议列定义字段） |
|---|---|---|
| `name` | `char *` | 列名（别名，`name`） |
| `db` | `char *` | 数据库/schema 名（`schema`） |
| `table` | `char *` | 表名（别名，`table`） |
| `org_name` | `char *` | 原始列名（`org_name`） |
| `type` | `char *` | 列类型字符串（由 `datatype2str(data_type)` 转换，如 `LONG`/`VAR_STRING`/`NEWDECIMAL`） |
| `charsetnr` | `unsigned int` | 字符集/校对编号 |
| `length` | `unsigned long` | 列长度（协议 `column_length`） |
| `flags` | `unsigned int` | 列标志位 |
| `decimals` | `unsigned char` | 小数位数 |

### 8.5 单元格：`c_mysql_cell_t`（`src/c_mysql_con.h`）

| 字段 | 类型 | 含义 |
|---|---|---|
| `data` | `char *` | 单元格文本数据（NUL 结尾）；当 `is_null==1` 时为 `NULL` |
| `len` | `size_t` | 数据长度（字节数，不含结尾 NUL） |
| `is_null` | `int` | 是否为 SQL `NULL`（1=NULL，0=非 NULL） |

> 文本协议下，所有非 NULL 值都以字符串形式传输；数值/时间类型由客户端按需转换（本项目提供 `get_int64/get_double` 辅助转换）。

### 8.6 解析器内部结构：`mysql_parser_t`（`src/mysql_parser.h`）

| 字段 | 类型 | 含义 |
|---|---|---|
| `offset` | `size_t` | 当前解析偏移（相对 `buf`） |
| `cmd` | `int` | 当前命令类型（如 `MYSQL_COM_QUERY`） |
| `packet_type` | `int` | 最近解析到的包类型（OK/ERR/EOF/RESULT/LOCAL_INLINE 等） |
| `parse` | 函数指针 | 当前解析状态机函数 |
| `net_state_offset` | `size_t` | ERR 包中 SQLSTATE 在 `buf` 内的偏移 |
| `err_msg_offset` | `size_t` | ERR 包中错误消息偏移（`(size_t)-1` 表示无） |
| `err_msg_len` | `int` | ERR 包错误消息长度 |
| `local_inline_offset` | `size_t` | LOCAL INFILE 文件名偏移 |
| `local_inline_length` | `int` | LOCAL INFILE 文件名长度 |
| `buf` | `const void *` | 当前解析所指向的缓冲区（指向传入的 payload） |
| `error` | `int` | 服务端错误码（ERR 包） |
| `result_set_count` | `int` | 已解析结果集数量 |
| `result_set_list` | `struct list_head` | 结果集链表头（`__mysql_result_set.list`） |
| `current_result_set` | `struct __mysql_result_set *` | 当前正在构建的结果集 |
| `current_field_count` | `int` | 当前已解析的列定义数量 |

### 8.7 解析器结果集：`struct __mysql_result_set`（`src/mysql_parser.h/.c`）

| 字段 | 类型 | 含义 |
|---|---|---|
| `list` | `struct list_head` | 链表节点（挂到 `parser->result_set_list`） |
| `type` | `int` | 结果类型（`MYSQL_PACKET_OK` 或 `MYSQL_PACKET_GET_RESULT`） |
| `server_status` | `int` | 服务器状态标志（来自 OK/EOF） |
| `field_count` | `int` | 列数 |
| `row_count` | `int` | 行数 |
| `rows_begin_offset` | `size_t` | 行数据起始偏移（列定义 EOF 后） |
| `rows_end_offset` | `size_t` | 行数据结束偏移（结果集 EOF 前） |
| `fields` | `mysql_field_t **` | 列定义指针数组 |
| `affected_rows` | `unsigned long long` | 受影响行数（OK 结果） |
| `insert_id` | `unsigned long long` | 插入 ID（OK 结果） |
| `warning_count` | `int` | 警告数 |
| `info_offset` | `size_t` | OK 包 info 字符串偏移 |
| `info_len` | `int` | OK 包 info 字符串长度 |

### 8.8 列定义（解析层）：`mysql_field_t`（`src/mysql_parser.h`）

| 字段 | 类型 | 含义 |
|---|---|---|
| `name_offset` / `name_length` | `size_t` / `int` | 列名在包缓冲中的偏移与长度 |
| `org_name_offset` / `org_name_length` | `size_t` / `int` | 原始列名偏移与长度 |
| `table_offset` / `table_length` | `size_t` / `int` | 表名偏移与长度 |
| `org_table_offset` / `org_table_length` | `size_t` / `int` | 原始表名偏移与长度 |
| `db_offset` / `db_length` | `size_t` / `int` | 数据库名偏移与长度 |
| `catalog_offset` / `catalog_length` | `size_t` / `int` | catalog（通常 `def`）偏移与长度 |
| `def_offset` / `def_length` | `size_t` / `int` | 默认值偏移与长度（`COM_FIELD_LIST` 场景） |
| `length` | `int` | 列长度（协议字段） |
| `flags` | `int` | 列标志位 |
| `decimals` | `int` | 小数位 |
| `charsetnr` | `int` | 字符集/校对编号 |
| `data_type` | `int` | 列类型枚举值（见 `mysql_types.h`） |

---

## 9. 常用标志位与枚举（本项目使用/定义）

### 9.1 能力标志（Capability Flags，部分）

| 宏（本项目） | 值 | 含义 | 本项目用途 |
|---|---:|---|---|
| `MYSQL_CAPFLAG_CLIENT_LONG_PASSWORD` | `0x00000001` | 支持长密码认证（历史兼容） | 置位请求 |
| `MYSQL_CAPFLAG_CLIENT_FOUND_ROWS` | `0x00000002` | UPDATE 返回匹配行数而非变更行数 | 定义了常量（未强制设置） |
| `MYSQL_CAPFLAG_CLIENT_LONG_FLAG` | `0x00000004` | 支持更长列标志 | 置位请求 |
| `MYSQL_CAPFLAG_CLIENT_CONNECT_WITH_DB` | `0x00000008` | 握手响应中携带初始数据库名 | 提供 db 时置位 |
| `MYSQL_CAPFLAG_CLIENT_LOCAL_FILES` | `0x00000080` | 允许 LOCAL INFILE | 定义了常量（未主动开启） |
| `MYSQL_CAPFLAG_CLIENT_PROTOCOL_41` | `0x00000200` | 使用 4.1+ 协议（HandshakeResponse41 等） | 必须使用 |
| `MYSQL_CAPFLAG_CLIENT_SECURE_CONNECTION` | `0x00008000` | 支持 4.1 安全认证（20 字节 scramble） | 置位请求 |
| `MYSQL_CAPFLAG_CLIENT_MULTI_STATEMENTS` | `0x00010000` | 支持多语句 | 置位请求 |
| `MYSQL_CAPFLAG_CLIENT_MULTI_RESULTS` | `0x00020000` | 支持多结果集 | 置位请求 |
| `MYSQL_CAPFLAG_CLIENT_PS_MULTI_RESULTS` | `0x00040000` | PS 多结果集 | 置位请求 |
| `MYSQL_CAPFLAG_CLIENT_PLUGIN_AUTH` | `0x00080000` | 支持插件认证（携带插件名/lenenc auth） | 置位请求 |

> 实际发送时会与服务端能力做 `AND` 裁剪：`client_flag &= server_cap_flags`。

### 9.2 状态标志（Status Flags，部分）

| 宏 | 值 | 含义 |
|---|---:|---|
| `MYSQL_SERVER_MORE_RESULTS_EXIST` | `0x0008` | 还有更多结果集待读取 |
| `MYSQL_SERVER_SESSION_STATE_CHANGED` | `0x4000` | OK 包包含会话状态变更信息 |

### 9.3 命令枚举（部分，`mysql_types.h`）

| 名称 | 值 | 含义 |
|---|---:|---|
| `MYSQL_COM_QUIT` | 1 | 关闭连接 |
| `MYSQL_COM_INIT_DB` | 2 | 切换默认数据库 |
| `MYSQL_COM_QUERY` | 3 | 执行 SQL 文本 |
| `MYSQL_COM_PING` | 14 | 心跳探活 |
| ... | ... | 其他命令（本项目未实现） |

### 9.4 列类型枚举（部分，`mysql_types.h`）

常见值（用于 `mysql_field_t.data_type` / `c_mysql_col_t.type` 映射）：

| 枚举 | 值(典型) | 显示名 | 说明 |
|---|---:|---|---|
| `MYSQL_TYPE_LONG` | 3 | `LONG` | 32 位整数 |
| `MYSQL_TYPE_LONGLONG` | 8 | `LONGLONG` | 64 位整数 |
| `MYSQL_TYPE_VAR_STRING` | 253 | `VAR_STRING` | 变长字符串（常见于 VARCHAR） |
| `MYSQL_TYPE_STRING` | 254 | `STRING` | 定长字符串/CHAR |
| `MYSQL_TYPE_BLOB` | 252 | `BLOB` | BLOB/TEXT 家族（含 TEXT） |
| `MYSQL_TYPE_NEWDECIMAL` | 246 | `NEWDECIMAL` | DECIMAL |
| `MYSQL_TYPE_DATETIME` | 12 | `DATETIME` | 日期时间 |
| `MYSQL_TYPE_TIMESTAMP` | 7 | `TIMESTAMP` | 时间戳 |
| `MYSQL_TYPE_NULL` | 6 | `NULL` | NULL 类型标记 |
| ... | ... | ... | 见 `mysql_types.h` / `datatype2str()` |

> 文本协议结果行中，值本身通常以 lenenc-string 传输；`column_type` 用于表达列元数据语义。

---

## 10. 一次典型 COM_QUERY 的报文交互（示例）

以 `SELECT id, name FROM users` 为例：

1. **客户端 → 服务端**：Packet(`seq=0`)
   - `03` `SELECT id, name FROM users`
2. **服务端 → 客户端**：Packet(`seq=1`)
   - ColumnCount = `0x02`
3. **服务端 → 客户端**：Packet(`seq=2`)
   - ColumnDefinition（id）
4. **服务端 → 客户端**：Packet(`seq=3`)
   - ColumnDefinition（name）
5. **服务端 → 客户端**：Packet(`seq=4`)
   - EOF（列定义结束，旧协议）
6. **服务端 → 客户端**：Packet(`seq=5..n-1`)
   - ResultsetRow（每行一个包；NULL 用 `0xFB`，否则 lenenc-str）
7. **服务端 → 客户端**：Packet(`seq=n`)
   - EOF/OK（行结束；若 `SERVER_MORE_RESULTS_EXIST` 置位则后续还有结果集）

无结果集命令（如 `INSERT`）则直接返回 OK 包（或 ERR 包）。

---

## 11. MySQL 与 MariaDB 兼容性备注

- **基础协议兼容**：MariaDB 与 MySQL 在经典协议（握手、包格式、OK/ERR/文本结果集）上保持高度兼容，本项目使用的公共子集可同时对接 MySQL/MariaDB。
- **版本字符串**：MariaDB 握手中的 `server_version` 通常包含 `MariaDB`（如 `12.3.4-MariaDB`），本项目原样保存。
- **认证插件**：
  - MariaDB 常见默认可能是 `mysql_native_password` 或其它插件（取决于版本/配置）。
  - MySQL 8+ 常见默认 `caching_sha2_password`。本项目支持其 fast-auth 成功路径与 AuthSwitch。
- **能力位/扩展**：MariaDB 有部分扩展能力位与会话跟踪扩展；本项目仅依赖并解析通用字段/标志，对未知扩展保持忽略或最小兼容。
- **EOF 弃用（CLIENT_DEPRECATE_EOF）**：新协议可用 OK 包替代 EOF 包。本项目解析器当前显式处理 EOF 包（`0xFE`）和 OK 包（`0x00`）；对 `DEPRECATE_EOF` 的完整分支未专门建模，但对常见 MariaDB/MySQL 文本结果集兼容。

---

## 12. 本项目实现限制与边界

- 仅支持**同步阻塞** TCP；无超时/非阻塞/连接池/TLS。
- 认证仅覆盖：`mysql_native_password`、`caching_sha2_password` fast-auth；不支持 `sha256_password` 全流程、`ed25519`、TLS 客户端证书等。
- 命令层主要实现 `COM_QUERY/PING/INIT_DB/QUIT`；不支持 prepared statement 二进制协议、`LOCAL INFILE` 上传、压缩协议。
- 结果集一次性缓冲到内存（`c_mysql_result_t`）；超大结果集会占用较多内存。
- 多结果集：解析器链表可容纳，但对外 API 默认取首个结果集。
- `c_mysql_exec_sql()` 内部对返回包类型做了基础判断（OK/ERR/LOCAL_INFILE/RESULTSET），结果集通过 `mysql_parser` 解析。

---

## 13. 参考

- MySQL 8.0 Client/Server Protocol（官方文档）：https://dev.mysql.com/doc/dev/mysql-server/latest/PAGE_PROTOCOL.html
- MySQL Protocol::Handshake：https://dev.mysql.com/doc/dev/mysql-server/latest/page_protocol_connection_phase_packets_protocol_handshake_v10.html
- MySQL Protocol::HandshakeResponse41：https://dev.mysql.com/doc/dev/mysql-server/latest/page_protocol_connection_phase_packets_protocol_handshake_response.html
- MySQL Protocol Text Resultset：https://dev.mysql.com/doc/dev/mysql-server/latest/page_protocol_com_query_response_text_resultset.html
- MariaDB Client/Server Protocol：https://mariadb.com/kb/en/clientserver-protocol/
- 本项目源码：
  - `src/mysql_stream.h/.c`
  - `src/mysql_parser.h/.c`
  - `src/mysql_byteorder.h/.c`
  - `src/mysql_types.h`
  - `src/c_mysql_con.h/.c`
  - `ref/workflow-master/src/protocol/MySQLMessage.cc`（行为参考）

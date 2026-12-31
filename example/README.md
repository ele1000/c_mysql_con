# c_mysql_con 分步 CRUD 示例集

本目录将数据库操作拆分为 **5 个独立可执行程序**，既可以按 `01 -> 05` 顺序串联运行，也可以**任意单独运行**（每个程序内部会自动确保数据库/表及种子数据就绪）。

## 示例程序列表

| 源文件 | 生成可执行文件 | 演示内容 |
| :--- | :--- | :--- |
| `01_connect_and_schema.c` | `build/example_01_connect_and_schema.exe` | URL 连接、获取服务端版本、`c_mysql_ping()`（`COM_PING`）、建库、`c_mysql_select_db()`（`COM_INIT_DB`）、建表与 `DESCRIBE` |
| `02_create_insert.c` | `build/example_02_create_insert.exe` | **Create**：`c_mysql_escape_string()` 转义特殊字符（单引号/换行/反斜杠）、单条插入取 `insert_id`、批量插入（含 `NULL`） |
| `03_read_select.c` | `build/example_03_read_select.exe` | **Read**：全表查询、按列名查找索引并转换为 `int64`/`double`/`string`、`WHERE + ORDER BY + LIMIT` 条件过滤、聚合查询（`COUNT`/`AVG`/`SUM`） |
| `04_update_and_transaction.c` | `build/example_04_update_and_transaction.exe` | **Update & 事务**：普通条件更新、转账事务提交（`c_mysql_begin` + `c_mysql_commit`）、误清空余额后的事务回滚（`c_mysql_begin` + `c_mysql_rollback`） |
| `05_delete_and_errors.c` | `build/example_05_delete_and_errors.exe` | **Delete & 错误处理**：条件删除记录并检查 `affected_rows`、捕获唯一键冲突（`1062`/`23000`）与表不存在（`1146`/`42S02`）并验证连接继续可用 |
| `06_insert_binary_blob.c` | `build/example_06_insert_binary_blob.exe` | **??? BLOB ??**??? `img1.png`?? `0x...` ????????? `LONGBLOB`??? `HEX()`/`LENGTH()` ????????? |
| `example_common.h` | （公共头文件） | 默认连接 URL、表格化结果集打印函数、建表与种子数据辅助函数 |

## 编译与运行

在 MSYS2 环境（`D:\msys64`）下构建：

```bash
export PATH=/usr/bin:$PATH
cmake -S /d/projects/c_mysql_con -B /d/projects/c_mysql_con/build -G "Unix Makefiles" \
  -DCMAKE_C_COMPILER=/usr/bin/gcc.exe \
  -DCMAKE_MAKE_PROGRAM=/usr/bin/make.exe
cmake --build /d/projects/c_mysql_con/build -j 4
```

按顺序运行全部示例（默认连接 `mysql://jack:switch@127.0.0.1:3306/?charset=utf8mb4`）：

```bash
/d/projects/c_mysql_con/build/example_01_connect_and_schema.exe
/d/projects/c_mysql_con/build/example_02_create_insert.exe
/d/projects/c_mysql_con/build/example_03_read_select.exe
/d/projects/c_mysql_con/build/example_04_update_and_transaction.exe
/d/projects/c_mysql_con/build/example_05_delete_and_errors.exe
/d/projects/c_mysql_con/build/example_06_insert_binary_blob.exe "mysql://jack:switch@127.0.0.1:3306/?charset=utf8mb4" ./example/img1.png ./img1_from_db.png
```

所有程序均支持通过第一个命令行参数传入自定义连接 URL，例如：

```bash
/d/projects/c_mysql_con/build/example_03_read_select.exe "mysql://jack:switch@127.0.0.1:3306/?charset=utf8mb4"
```

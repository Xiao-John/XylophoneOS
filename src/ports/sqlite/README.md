# SQLite 命令行 3.54.1

## 状态

`thirdparty.sqlite` 提供 [SQLite CLI](https://sqlite.org/cli.html) 的 `/usr/bin/sqlite3`。
可在工作盘建库、运行 SQL、跨进程重新打开，附[音高表](notes.sql)和上游手册。
[port.json](port.json) 记录 XPK 摘要和客体证据。

## 构建

从仓库根运行。将 `XOS_SDK` 指向与 [profile](../_local/profile.json) 匹配的
glibc SDK，将[锁文件](source_lock.json)指定的归档放入本地缓存。

```sh
export XOS_SOURCE_ARCHIVE="$PWD/.cache/xos_seed/local_ports/sqlite-autoconf-3540100.tar.gz"
export XOS_OUT="$PWD/build/local_ports/sqlite"
python3 src/ports/sqlite/build.py
```

配方把上游 `shell.c`、`sqlite3.c` 和已有的[用户态 VFS](../cpython/sqlite/xos_vfs.c)
静态链接，校验归档、VFS 及[许可说明](../cpython/sqlite/UPSTREAM_LICENSE.md)摘要。
[CLI 补丁](patches/0001_cli_environment.patch) 使无用户数据库的构建通过环境读取
主目录，跳过 SDK 声明为桩的信号处理。保留上游版权声明和 XOS 侧 Apache-2.0 许可。

## 安装与验证

`XOS_IMAGE` 为原工作盘，`XOS_INSTALLED` 为新的输出盘路径。

```sh
profile=src/ports/_local/profile.json
pkg="$XOS_OUT/thirdparty.sqlite-3.54.1.xpk"
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
python3 scripts/xypm.py install "$pkg" --profile "$profile" --offline \
  --image "$XOS_IMAGE" --output-image "$XOS_INSTALLED"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$XOS_INSTALLED"
```

在可写盘上选一个新数据库路径。xsh 输入下列命令，dash 直接从 `/usr/bin/sqlite3` 开始。

```text
exec-file /usr/bin/sqlite3 -batch -init /usr/share/sqlite/notes.sql /demo.db .quit
exec-file /usr/bin/sqlite3 -batch /demo.db .tables
```

第一条提交三行并按频率输出 `A4|440`、`C5|523` 和 `E5|659`，重复运行不重复插入。
第二条列出 `notes`。客体验证另做更新、回滚和 `PRAGMA integrity_check`，
主机用独立 SQLite 连接打开客体落盘的数据库，核对结构及内容。

## 已知限制

每个数据库同时只供一个进程使用。使用回滚日志和内存临时表，未启用 WAL、
动态扩展、Shell 子命令及管道。主目录不可用时会提示读不到 `~/.sqliterc`，
指定 `-init` 可直接运行脚本。此 SDK 的进程资源统计、链接和文件时间等接口
有缺口，验证范围限 SQL 和这里列出的元命令。

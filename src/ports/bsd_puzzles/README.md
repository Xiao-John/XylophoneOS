# BSD Games 2.17 月相与字母谜题

## 状态

`thirdparty.bsd-puzzles` 安装 `pom` 和 `caesar`。前者按日期估算月相，
后者轮转英文字母，可以和朋友互出短谜题。
[端口登记](port.json)记录包摘要、验证阶段和证据入口。

## 构建

[来源锁](source_lock.json)与另两个 BSD 工具包共用
[Debian 保存的 BSD Games 2.17 原始归档](https://deb.debian.org/debian/pool/main/b/bsdgames/)。
SHA-256 已核对 `bsdgames_2.17-35.dsc`，包内保留 `COPYING`、两份
BSD-3-Clause 文件声明和两份上游手册。

将 `XOS_SDK` 指向配套静态 glibc SDK 构建根目录，`XOS_SOURCES` 指向归档目录。

```sh
export XOS_SOURCE_ARCHIVE="$XOS_SOURCES/bsdgames_2.17.orig.tar.gz"
export XOS_OUT="$PWD/build/local_ports/packages/bsd_puzzles"
python3 src/ports/bsd_puzzles/build.py
pkg="$XOS_OUT/thirdparty.bsd-puzzles-2.17.xpk"
profile=src/ports/_local/profile.json
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
```

[补丁](patches/0001_console_arguments.patch)给 `caesar` 增加命令行文字参数，
保留标准输入。日期和偏移量解析会检查无效输入。普通用户安装采用
`NO_SETGID`，省去 SDK 中仅有桩实现的 `getgid` 和 `setregid`。

## 安装与验证

`XOS_IMAGE` 指向停机的同 profile 输入盘，`XOS_NEXT_IMAGE` 指定新输出盘。

```sh
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" \
  --image "$XOS_IMAGE" --output-image "$XOS_NEXT_IMAGE"
```

启动新盘，在 xsh 输入以下命令。在 dash 可省去 `exec-file`。

```text
exec-file /usr/bin/caesar 13 Hello XOS
exec-file /usr/bin/caesar 13 Uryyb KBF
exec-file /usr/bin/pom 1998011217
exec-file /usr/bin/pom 2003010220
exec-file /usr/bin/pom 2003023100
exec-file /usr/bin/caesar bad XOS
```

前两条把 `Hello XOS` 变为 `Uryyb KBF` 再还原。后两组有效日期分别
应显示满月 `Full`、新月 `New`。四条均返回 0。最后两条分别报告
`illegal time format`、`bad rotation value` 并返回 1。
宿主普通版和 ASan/UBSan 版在 `TZ=UTC0` 下均通过 24 项上游月相测试、
3 项轮转测试和上述六条命令的输出与退出码检查。

## 已知限制

本包按普通用户安装。NO_SETGID 跳过上游入口的组切换，见 [PL-0022](../../../docs/ports_ledger.md)。

`pom` 的完整时间参数为本地年月日小时 `YYYYMMDDHH`，基于上游近似算法。
输出里的过去或未来时态取决于当前系统时钟。`caesar` 仅轮转英文字母，
例子里的 13 是 26 的一半，因此轮转两次可以复原。

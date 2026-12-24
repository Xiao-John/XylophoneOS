# BSD Games 2.17 文字玩具

## 状态

`thirdparty.bsd-games` 安装四个独立终端命令。用 `morse` 收发摩斯码，
`ppt` 打印或读取穿孔纸带，`bcd` 画穿孔卡，`pig` 把英文改写成猪拉丁语。
[端口登记](port.json)记录包摘要、验证阶段和证据入口。

## 构建

[来源锁](source_lock.json)与 `bsd_numbers` 共用
[Debian 保存的 BSD Games 2.17 原始归档](https://deb.debian.org/debian/pool/main/b/bsdgames/)。
SHA-256 已与 `bsdgames_2.17-35.dsc` 核对。包内保留 `COPYING`、四份
BSD-3-Clause 文件声明和上游手册 `bcd.6`、`pig.6`。

将 `XOS_SDK` 指向配套静态 glibc SDK 构建根目录，`XOS_SOURCES` 指向归档目录，
从仓库根运行。

```sh
export XOS_SOURCE_ARCHIVE="$XOS_SOURCES/bsdgames_2.17.orig.tar.gz"
export XOS_OUT="$PWD/build/local_ports/packages/bsd_games"
python3 src/ports/bsd_games/build.py
pkg="$XOS_OUT/thirdparty.bsd-games-2.17.xpk"
profile=src/ports/_local/profile.json
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
```

[移植补丁](patches/0001_file_arguments.patch)保留标准输入，并加入 `pig file`、
`bcd -f file` 和 `ppt -d file`。普通用户安装启用 `NO_SETGID`，省去 SDK 中仅有
桩实现的 `getgid`、`setregid`。另修正无末尾换行时的最后一个单词和摩斯字符，
检查字符旋转缓存、纸带行偏移和读写错误。

## 安装与验证

`XOS_IMAGE` 指向停机的同 profile 输入盘，`XOS_NEXT_IMAGE` 指定新输出盘。

```sh
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" \
  --image "$XOS_IMAGE" --output-image "$XOS_NEXT_IMAGE"
```

启动新盘，在 xsh 使用以下命令。在 dash 可省去 `exec-file`。

```text
exec-file /usr/bin/morse -s SOS
exec-file /usr/bin/morse -d -- ... --- ...
exec-file /usr/bin/ppt XOS
exec-file /usr/bin/ppt -d /usr/share/bsd_games/tape.txt
exec-file /usr/bin/bcd -f /usr/share/bsd_games/words.txt
exec-file /usr/bin/pig /usr/share/bsd_games/words.txt
```

前两条将 SOS 编成点划，再还原为 `SOS`。第三条画出字母 XOS 对应的
[纸带](tape.txt)，第四条将纸带还原为 `XOS`。最后两条读取同一份[短文](words.txt)，
一个显示含 `/HELLO, XOS!` 的穿孔卡，另一个输出 `Ellohay, OSXAY!` 和
`Isthay isway away esttay.`。以上均返回 0。
`morse -z` 报告用法并返回 1。将三条文件命令的输入改为不存在的
`/missing.txt` 时，各自报告该路径并返回 1。
宿主普通版和 ASan/UBSan 版均通过 18 项上游测试和样例文件验证。

## 已知限制

本包按普通用户安装。NO_SETGID 跳过上游入口的组切换，见 [PL-0022](../../../docs/ports_ledger.md)。

这些命令面向 ASCII。穿孔卡每张显示前 48 列，`pig` 接受的单词最长 1024 字母。
`morse` 编码结尾附带上游的结束信号 `...-.-`，未知点划组合解码为小写 `x`。

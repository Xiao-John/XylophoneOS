# BSD Games 2.17 数字工具

## 状态

`thirdparty.bsd-numbers` 安装三个命令及相应的上游手册原文。
`factor` 分解质因数，`primes` 列出区间内的素数，`number` 把十进制数读成英文。
[端口登记](port.json)记录包摘要、验证阶段和证据入口。

## 构建

[来源锁](source_lock.json)指定 [Debian 保存的 BSD Games 2.17 原始归档](https://deb.debian.org/debian/pool/main/b/bsdgames/)
和 SHA-256，已与同目录 `bsdgames_2.17-35.dsc` 核对。与 `bsd_games` 共用这份归档。
包内保留完整 `COPYING` 和各编译单元的 BSD-3-Clause 版权声明。

将 `XOS_SDK` 设为配套静态 glibc SDK 构建根目录，`XOS_SOURCES` 设为归档目录，
从仓库根运行。

```sh
export XOS_SOURCE_ARCHIVE="$XOS_SOURCES/bsdgames_2.17.orig.tar.gz"
export XOS_OUT="$PWD/build/local_ports/packages/bsd_numbers"
python3 src/ports/bsd_numbers/build.py
pkg="$XOS_OUT/thirdparty.bsd-numbers-2.17.xpk"
profile=src/ports/_local/profile.json
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
```

[补丁](patches/0001_numeric_limits.patch)加入 `NO_SETGID` 构建选项。
普通用户安装的命令无需撤回游戏组权限，可省去 SDK 中只有桩实现的
`getgid`、`setregid` 调用。上游 `lint` 开关跳过 NetBSD 的版本字符串宏。
无 OpenSSL 的实现用表中截至 65537 的素数，补丁在 64 位环境中将输入限制到
该表支持的 32 位范围，修正筛表末端读取、越界指针计算和无效参数的退出状态。

## 安装与验证

`XOS_IMAGE` 指向已停机的同 profile 输入盘，`XOS_NEXT_IMAGE` 指定新输出盘。

```sh
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" \
  --image "$XOS_IMAGE" --output-image "$XOS_NEXT_IMAGE"
```

启动新盘，在 xsh 使用以下命令。在 dash 可省去 `exec-file`。

```text
exec-file /usr/bin/factor 123456789
exec-file /usr/bin/primes 65521 65548
exec-file /usr/bin/number -l 1234
exec-file /usr/bin/factor 4294967296
exec-file /usr/bin/primes 42 10
exec-file /usr/bin/number abc
```

前三条分别输出 `123456789: 3 3 3607 3803`，逐行输出 65521、65537、65539、65543，
以及 `one thousand two hundred thirty-four`，均返回 0。后三条分别诊断超出上限、
区间逆序、非法数字，均返回 1。

宿主普通版和 ASan/UBSan 版均逐字节核对 11 项上游测试，覆盖命令行、标准输入、
负小数和十亿附近的素数。另测得 `primes 0 10000000` 正好输出 664579 行。

## 已知限制

本包按普通用户安装。NO_SETGID 跳过上游入口的组切换，见 [PL-0022](../../../docs/ports_ledger.md)。

`factor`、`primes` 的最大输入为 4294967295。按上游习惯，`factor` 遇到 0 即结束，
`primes` 包含起点、排除终点，省略终点时将一直筛到最大值。
`number -l -- -0.1` 可读负小数，输入使用十进制记法。

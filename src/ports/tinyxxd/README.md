# TinyXXD 1.3.17

## 状态

`thirdparty.tinyxxd` 安装 `/usr/bin/tinyxxd`。它能浏览文件内容、打印纯十六进制、
生成 C 数组，也可以从十六进制文本还原二进制文件。
[端口登记](port.json)记录包摘要、验证状态和证据入口。

## 构建

[来源锁](source_lock.json)指定 [上游 v1.3.17](https://github.com/xyproto/tinyxxd/tree/v1.3.17)
的归档、提交与 SHA-256。归档中的 `main.c`、`LICENSE` 和 `AUTHORS.md`
已逐字节对照该提交。包内保留完整双许可和作者名单。
将 `XOS_SDK` 指向配套静态 glibc SDK 的构建根目录，在仓库根离线运行。

```sh
export XOS_SOURCE_ARCHIVE="$PWD/.cache/xos_seed/local_ports/tinyxxd-1.3.17.tar.gz"
export XOS_OUT="$PWD/build/local_ports/tinyxxd"
python3 src/ports/tinyxxd/build.py
pkg="$XOS_OUT/thirdparty.tinyxxd-1.3.17.xpk"
profile=src/ports/_local/profile.json
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
```

上游把 128 KiB 输入缓冲区放在 `main` 局部配置内。
[缓冲区补丁](patches/0001_input_buffer.patch)将每批读入量调整为 16 KiB。
以当前 SDK 的 GCC 16.2.0、`-O2 -std=c99 -mno-red-zone -fstack-usage`
测得 `main` 栈帧估计从 131,840 字节降至 16,896 字节。该估计只覆盖函数自身。
配方对超过 32 KiB 的栈帧启用编译错误。

## 安装与验证

用同一 profile 的工作盘离线安装，`XOS_IMAGE` 和 `XOS_NEXT_IMAGE` 分别指定
停机的输入盘和新输出盘。

```sh
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" \
  --image "$XOS_IMAGE" --output-image "$XOS_NEXT_IMAGE"
```

启动新盘后，在 xsh 用 `exec-file` 调用。dash 可直接输入从 `/usr/bin/` 开始的部分。
使用新文件 `/dump.hex` 和 `/round.bin`。

```text
exec-file /usr/bin/tinyxxd -p -l 4 /usr/bin/tinyxxd
exec-file /usr/bin/tinyxxd -p -l 64 /usr/bin/tinyxxd /dump.hex
exec-file /usr/bin/tinyxxd -r -p /dump.hex /round.bin
exec-file /usr/bin/tinyxxd -p -l 4 /round.bin
exec-file /usr/bin/tinyxxd -p /missing.bin
```

第一和第四条均应打印 ELF 文件头 `7f454c46`。中间两条完成 64 字节的正反转换。
最后一条读取不存在的文件应返回 2，诊断含 `missing.bin`。

## 已知限制

`-r` 会按上游语义修改指定文件，保留未覆盖的尾部字节。要产生长度与输入相同的
新副本，请指定一个新文件。可用 `-Rnever` 关闭彩色显示。

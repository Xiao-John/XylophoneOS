# sbase 0.1 字节与文件工具

## 状态

`thirdparty.sbase-bytes` 提供字节查看、可打印文本提取、CRC 校验与文件拆分功能。各命令分别安装在 `/usr/bin/`，
原版手册位于 `/usr/share/man/man1/`。包的 SHA-256、验证状态和证据入口见
[port.json](port.json)。

## 构建

与 [sbase 文本工具](../sbase_text/README.md) 共用一份
[上游归档](https://dl.suckless.org/sbase/sbase-0.1.tar.gz)，本地路径由
`XOS_SOURCE_ARCHIVE` 指定。[源码锁](source_lock.json) 记录归档名和 SHA-256。
`XOS_SDK` 指向匹配[本地 glibc profile](../_local/profile.json) 的 SDK 根目录。
在仓库根目录运行以下命令，选择独立的输出目录。

```sh
export XOS_OUT="$PWD/build/local_ports/sbase_bytes"
python3 src/ports/sbase_bytes/build.py
```

[边界补丁](patches/0001_byte_boundaries.patch) 让 `od` 在选定整数宽度内累积数值，
`strings` 记录每段文字的起始字节并在文件结束时补齐行尾，
`split` 检查后缀长度和分片关闭错误。包中保留上游 MIT 许可和所用文件的独立声明。

## 安装与验证

`XOS_IMAGE` 指向空白 FAT 工作盘或已使用相同 profile 的盘，`XOS_INSTALLED` 指向新盘。

```sh
profile=src/ports/_local/profile.json
pkg="$XOS_OUT/thirdparty.sbase-bytes-0.1.xpk"
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" \
  --image "$XOS_IMAGE" --output-image "$XOS_INSTALLED"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$XOS_INSTALLED"
```

以下示例在 xsh 中运行，dash 从每行的 `/usr/bin/` 开始输入。

配方生成一个 16 字节的二进制样本 `labels.bin`。其中依次是 XOS1、mango 和 lime，
每一段以一个零字节结束。拆分示例将文件写到可写工作盘根目录。

```text
exec-file /usr/bin/od -A x -t x1 /usr/share/sbase_bytes/labels.bin
exec-file /usr/bin/strings -t d /usr/share/sbase_bytes/labels.bin
exec-file /usr/bin/cksum /usr/share/sbase_bytes/labels.bin
exec-file /usr/bin/split -d -b 8 /usr/share/sbase_bytes/labels.bin /chunk
exec-file /usr/bin/cksum /chunk00 /chunk01
```

| 命令 | 预期结果，退出 0 | 错误用例，退出 1 |
| --- | --- | --- |
| `od` | 开头四个字节为 `58 4f 53 31`，末尾地址为 `0000010` | 读取 `/missing.bin` 时提示 `open /missing.bin:` |
| `strings` | 依次为 `0: XOS1`、`5: mango`、`11: lime` | 选项改为 `-n 0` 时提示 `strtonum 0: too small` |
| `cksum` | 原文件 CRC 为 3807078206，长度 16 字节 | 读取 `/missing.bin` 时提示 `open /missing.bin:` |
| `split` | 生成两个 8 字节分片，CRC 分别为 2215759043 和 3308296159 | 改用 `-b 0` 时提示 `size needs to be positive` |

## 已知限制

- `od` 的数值宽度上限为 8 字节。按原版手册，`-v` 始终启用。
- `strings` 默认选取至少四个连续的可打印字符，按 UTF-8 读取。控制字符或无效编码结束当前片段。
- `split` 使用前缀和后缀直接创建文件。示例占用 `/chunk00`、`/chunk01`，
  换用新前缀可保留上次生成的分片。

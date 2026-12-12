# sbase 0.1 文件比对与校验

## 状态

`thirdparty.sbase-check` 提供 `cmp`、`comm`、`sha256sum` 和 `sha512sum`，
每个程序都有独立的 `/usr/bin/` 入口和上游手册。包的 SHA-256、当前状态和证据入口见
[port.json](port.json)。

## 构建

与 [sbase 文本工具](../sbase_text/README.md) 共用一份
[上游归档](https://dl.suckless.org/sbase/sbase-0.1.tar.gz)。
[源码锁](source_lock.json) 的 SHA-256 与
[上游校验表](https://dl.suckless.org/sbase/sha256sums.txt) 一致。
将 `XOS_SDK` 指向和 [glibc profile](../_local/profile.json) 匹配的 SDK 根目录，
其中包含 `manifest.json` 和 `sysroot/`，然后在仓库根目录运行以下命令。

```sh
export XOS_SOURCE_ARCHIVE="$PWD/.cache/xos_seed/local_ports/sbase-0.1.tar.gz"
export XOS_OUT="$PWD/build/local_ports/sbase_check"
python3 src/ports/sbase_check/build.py
```

配方直接编译 sbase 0.1 的四个程序及对应的 `libutil` 源码。
两个 SHA 程序使用上游自带的实现。包内提供 MIT 许可和独立文件声明，
其中 `LicenseRef-Public-Domain` 对应 SHA 源码的公有领域声明。
配方用 Python 的 `hashlib` 生成两份示例校验清单供客体核对。

## 安装与验证

`XOS_IMAGE` 指向空白 FAT 工作盘或已使用相同 profile 的盘，`XOS_INSTALLED` 指向新盘。

```sh
profile=src/ports/_local/profile.json
pkg="$XOS_OUT/thirdparty.sbase-check-0.1.xpk"
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" \
  --image "$XOS_IMAGE" --output-image "$XOS_INSTALLED"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$XOS_INSTALLED"
```

### 客体示例

下列例子在 xsh 中运行，dash 可从每行的 `/usr/bin/` 开始输入。

```text
exec-file /usr/bin/cmp /usr/share/sbase_check/left.txt /usr/share/sbase_check/right.txt
exec-file /usr/bin/comm -12 /usr/share/sbase_check/left.txt /usr/share/sbase_check/right.txt
exec-file /usr/bin/comm -13 /usr/share/sbase_check/left.txt /usr/share/sbase_check/right.txt
exec-file /usr/bin/sha256sum -c /usr/share/sbase_check/sha256.txt
exec-file /usr/bin/sha512sum -c /usr/share/sbase_check/sha512.txt
```

| 命令 | 预期输出 | 退出码 |
| --- | --- | --- |
| `cmp` | 末尾为 `differ: byte 7, line 2` | 1 |
| `comm -12` | 两份文件共有的 `alpha`、`gamma`，各占一行 | 0 |
| `comm -13` | 仅在右侧文件中的 `delta` | 0 |
| 两个 `-c` 示例 | 依次打印两个文件的完整路径，每行以 `: OK` 结束 | 0 |

已有 `/user.txt` 时，可直接读取该文件。传入 XPK 路径即可核对二进制包的摘要或逐字节比对副本。

```text
exec-file /usr/bin/cmp -s /user.txt /user.txt
exec-file /usr/bin/sha256sum /user.txt
exec-file /usr/bin/sha512sum /user.txt
```

## 已知限制

- `cmp -s` 只返回状态。相同为 0，有差异为 1，文件打开失败为 2。
- `comm` 按字节顺序比较已排序的文本行。文件打开失败返回 1。
- 两种 SHA 命令按块读取数据，逐文件输出小写十六进制摘要、两个空格和文件名。
  文件打开失败、摘要不符或清单格式错误均返回 1。将示例中的
  `-c` 参数改成 `/usr/share/sbase_check/left.txt` 会报告三行格式错误。
- sbase 0.1 对空清单返回 0。核对清单时，检查每个预期路径都出现了 `: OK`。

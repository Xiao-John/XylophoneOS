# tree 2.3.2

## 状态

`thirdparty.tree` 提供 `/usr/bin/tree`，可以按层级列目录、按模式筛选或输出 JSON。
[上游归档](https://oldmanprogrammer.net/source.php?dir=projects/tree) 的手册和 XML DTD
随包安装在 `/usr/share/tree/doc/`。包的 SHA-256、验证状态和证据入口见 [port.json](port.json)。

## 构建

把 [源码锁](source_lock.json) 的归档存到 `.cache/xos_seed/local_ports/`。
在仓库根目录运行，`XOS_SDK` 指向与 [glibc profile](../_local/profile.json)
匹配的 SDK 目录，其中包含 `manifest.json` 和 `sysroot/`。

```sh
export XOS_SOURCE_ARCHIVE="$PWD/.cache/xos_seed/local_ports/tree-2.3.2.tgz"
export XOS_OUT="$PWD/build/local_ports/tree"
python3 src/ports/tree/build.py
```

配方静态链接上游目录遍历和输出代码，版本排序使用 SDK 的 `strverscmp`。
[数字 ID 补丁](patches/0001_numeric_ids.patch) 由 `TREE_NUMERIC_IDS` 启用。
输出目录包含 XPK 和 `build_receipt.json`，包内保留上游 `LICENSE`、贡献说明与 SDK 许可文本。

## 安装与验证

`XOS_IMAGE` 选择空白 FAT 工作盘或相同 profile 的工作盘，`XOS_INSTALLED` 指向新的输出盘。

```sh
profile=src/ports/_local/profile.json
pkg="$XOS_OUT/thirdparty.tree-2.3.2.xpk"
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" \
  --image "$XOS_IMAGE" --output-image "$XOS_INSTALLED"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$XOS_INSTALLED"
```

客体 xsh 用 `exec-file` 启动。dash 直接输入从 `/usr/bin/` 开始的部分。

```text
exec-file /usr/bin/tree -n -L 2 /usr/share/tree
exec-file /usr/bin/tree -J -n /usr/share/tree/doc
exec-file /usr/bin/tree -L 0
```

第二条输出应含 `tree.1` 和 `xml.dtd`，汇总为 1 个目录、2 个文件。第三条应提示
`Invalid level, must be greater than 0.`，退出码 1。若指定的根目录缺失，
上游提示 `error opening dir`，退出码 2。

## 已知限制

此 SDK 缺少 `pwd.h` 和 `grp.h`。补丁让 `-u`、`-g` 沿用上游按数字显示 UID/GID 的路径，
[FAT 的文件元数据](../../../docs/contracts/glibc_files_v1.md) 在该配置下将两者映射为 0。
`gethostname()` 在此 SDK 上不可用，`--hyperlink` 自动取主机名失败时会提示并使用
`localhost`。Linux 专属的扩展属性和 SELinux 标签选项不在这份构建中。

# bzip2 1.0.8

## 状态

`thirdparty.bzip2` 安装单个命令 `/usr/bin/bzip2`。适合压缩普通文件、还原
`.bz2` 和检测损坏的压缩流。上游 [bzip2](https://sourceware.org/bzip2/downloads.html)
的 7 个编解码单元直接静态链接到命令中。包保留了 Julian Seward 的
`LICENSE` 和 `README`，命令在帮助和版本输出中标明本地修改。

本地构建和客体状态、对应 XPK 的 SHA-256 和证据路径见 [port.json](port.json)。
上游归档摘要与 [CPython 压缩模块的 bzip2 锁](../cpython/compression/compression_lock.json) 一致。

## 构建

在仓库根使用与 [profile](../_local/profile.json) 匹配的 glibc SDK 构建目录。
目录应含 `manifest.json` 和 `sysroot/`。先把 [锁定的归档](source_lock.json)
放入本地缓存，然后离线运行下列命令。

```sh
export XOS_SOURCE_ARCHIVE="$PWD/.cache/xos_seed/local_ports/bzip2-1.0.8.tar.gz"
export XOS_OUT="$PWD/build/ports/bzip2"
python3 src/ports/bzip2/build.py
xpk="$XOS_OUT/thirdparty.bzip2-1.0.8.xpk"
profile=src/ports/_local/profile.json
python3 scripts/xypm.py verify --profile "$profile" "$xpk"
```

`XOS_SDK` 需预先指向上述 SDK。输出目录还包含 `build_receipt.json`。

## 安装与验证

使用同一 profile 的工作盘和新的输出路径。

```sh
python3 scripts/xypm.py install "$xpk" --offline --profile "$profile" \
  --image "$input_image" --output-image "$output_image"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$output_image"
```

在客体放入可替换的测试副本 `/bz.dat`，并保留原件供逐字节比对。下面可直接
在 dash 执行。xsh 在每行前加 `exec-file `。

```sh
/usr/bin/bzip2 -1kv /bz.dat
/usr/bin/bzip2 -tv /bz.dat.bz2
/usr/bin/bzip2 -dkfv /bz.dat.bz2
```

`-k` 保留输入，`-f` 在还原时替换同名测试副本。三步应返回 0，
完整性检查应输出 `ok`。恢复的文件应与原件相同，压缩结果可用宿主
`bz2.decompress` 回读。省略 `-f` 再次解压时，已有输出应触发
`already exists` 和退出码 1。对仅含普通文本的 `/bad.bz2` 执行
`/usr/bin/bzip2 -t /bad.bz2` 应输出 `bad magic number` 并返回 2。

## 已知限制

[CLI 补丁](patches/0001_xos_cli.patch) 在该 SDK 下使用 `unlink` 删除文件，
保留上游独占创建输出的方式。目标和源的文件权限、属主和属组投影必须
一致，否则报告错误并保留输入。当前配置跳过时间戳恢复与异步信号处理。
默认成功后删除输入，需同时保留两份文件时使用 `-k`。包只提供主命令，
解压使用 `-d`，恢复受损块的独立程序 `bzip2recover` 另行移植。

# Brotli 1.2.1

## 状态

`thirdparty.brotli` 安装 `/usr/bin/brotli`。同一程序可读写 `.br` 文件、
选择压缩质量和检查数据流。使用 [上游 v1.2.1](https://github.com/google/brotli/releases/tag/v1.2.1)
的命令行程序、内置字典和完整 C 编解码源码，包内保留 MIT 许可原文。
本地构建和客体状态、对应 XPK 的 SHA-256 及证据路径见 [port.json](port.json)。

## 构建

在仓库根，预先设置 `XOS_SDK` 为含 `manifest.json` 和 `sysroot/` 的
glibc SDK 构建目录。使用与 [profile](../_local/profile.json) 匹配的工具链
和 [锁定的归档](source_lock.json)，离线执行下列命令。

```sh
export XOS_SOURCE_ARCHIVE="$PWD/.cache/xos_seed/local_ports/brotli-1.2.1.tar.gz"
export XOS_OUT="$PWD/build/ports/brotli"
python3 src/ports/brotli/build.py
xpk="$XOS_OUT/thirdparty.brotli-1.2.1.xpk"
profile=src/ports/_local/profile.json
python3 scripts/xypm.py verify --profile "$profile" "$xpk"
```

配方使用上游 CMake 中 `c/common`、`c/dec` 和 `c/enc` 的源码组，直接静态
链接 `c/tools/brotli.c`。输出目录还包含 `build_receipt.json`。

## 安装与验证

使用同一 profile 的工作盘和新的输出路径。

```sh
python3 scripts/xypm.py install "$xpk" --offline --profile "$profile" \
  --image "$input_image" --output-image "$output_image"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$output_image"
```

向客体放入 `/br.dat` 供压缩测试。下面可直接在 dash 执行，xsh 在每行前加
`exec-file `。

```sh
/usr/bin/brotli -nv -q 3 -o /out.br /br.dat
/usr/bin/brotli -tv /out.br
/usr/bin/brotli -d -nv -o /br.out /out.br
```

三步应返回 0。手工回读 `/br.out` 和宿主独立解码 `/out.br`，两者均应与
`/br.dat` 字节一致。对恰含两个十六进制 `ff` 字节的 `/bad.br` 执行
`/usr/bin/brotli -t /bad.br`，应输出 `corrupt input` 并返回 1。
重复第一条命令应拒绝覆盖已存在的输出并返回 1。

## 已知限制

[CLI 补丁](patches/0001_xos_cli.patch) 在当前 SDK 下自动采用
`--no-copy-stat` 的文件行为，输出的属性和时间由工作盘决定。由于
`clock()` 不可用，`-v` 仅显示输入和输出字节数。样例使用压缩质量 3，
更高质量所需的内存和处理时间取决于输入文件。

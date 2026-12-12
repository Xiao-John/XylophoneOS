# MD4C 0.6.0

## 状态

`thirdparty.md4c` 提供 `/usr/bin/md2html`、示例 Markdown 和上游手册。解析器、
HTML 生成器和命令行都直接编译自 [MD4C v0.6.0](https://github.com/mity/md4c/tree/v0.6.0)。
包的 SHA-256、验证状态和证据入口见 [port.json](port.json)。

## 构建

把 [源码锁](source_lock.json) 指定的归档存到 `.cache/xos_seed/local_ports/`。
在仓库根目录运行，`XOS_SDK` 指向与 [glibc profile](../_local/profile.json)
匹配的 SDK 目录，其中包含 `manifest.json` 和 `sysroot/`。

```sh
export XOS_SOURCE_ARCHIVE="$PWD/.cache/xos_seed/local_ports/md4c-0.6.0.tar.gz"
export XOS_OUT="$PWD/build/local_ports/md4c"
python3 src/ports/md4c/build.py
```

配方按上游 CMake 的五个 C 文件及版本参数静态链接，产出 XPK 和
`build_receipt.json`。包内保留上游 `LICENSE.md` 和 SDK 许可文本。

## 安装与验证

`XOS_IMAGE` 选择空白 FAT 工作盘或相同 profile 的工作盘，`XOS_INSTALLED` 指向新的输出盘。

```sh
profile=src/ports/_local/profile.json
pkg="$XOS_OUT/thirdparty.md4c-0.6.0.xpk"
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" \
  --image "$XOS_IMAGE" --output-image "$XOS_INSTALLED"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$XOS_INSTALLED"
```

客体 xsh 用 `exec-file` 启动。dash 直接输入从 `/usr/bin/` 开始的部分。

```text
exec-file /usr/bin/md2html --github /usr/share/md4c/demo.md
exec-file /usr/bin/md2html --github -o /demo.html /usr/share/md4c/demo.md
exec-file /usr/bin/md2html /missing.md
```

前两条分别打印和保存同一段 102 字节的 HTML。示例覆盖标题、粗体、
删除线和代码转义。末条在文件缺失时打印 `Cannot open /missing.md.`，退出码 1。
用 `--full-html --html-title=XOS` 可为正文添加完整页面外壳。

## 已知限制

上游 CLI 会把输入和生成的 HTML 全部缓存在内存中。本 SDK 的 `clock()` 缺少实现，
`--stat` 在取不到时钟值时跳过计时输出。手册以原始 roff 文本保存在
`/usr/share/man/man1/md2html.1`。

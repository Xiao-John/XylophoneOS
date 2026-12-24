# Duktape 2.7.0

## 状态

`thirdparty.duktape` 提供 [Duktape](https://duktape.org/download) 上游的
`/usr/bin/duk`。可直接运行 JavaScript 文件，附[音阶示例](samples/notes.js)。
[port.json](port.json) 记录 XPK 摘要和客体证据。

## 构建

从仓库根运行。将 `XOS_SDK` 指向与 [profile](../_local/profile.json) 匹配的
glibc SDK 根目录，并按[来源锁](source_lock.json)准备归档。

```sh
export XOS_SOURCE_ARCHIVE="$PWD/.cache/xos_seed/local_ports/duktape-2.7.0.tar.xz"
export XOS_OUT="$PWD/build/local_ports/duktape"
python3 src/ports/duktape/build.py
```

配方静态编译发行包内的引擎、`duk_cmdline.c` 和四个配套模块，
保留原版 MIT 许可及作者清单。产物为 XPK 与 `build_receipt.json`。

## 安装与验证

选择与 profile 相符的工作盘 `XOS_IMAGE` 和新的输出盘路径 `XOS_INSTALLED`。

```sh
profile=src/ports/_local/profile.json
pkg="$XOS_OUT/thirdparty.duktape-2.7.0.xpk"
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
python3 scripts/xypm.py install "$pkg" --profile "$profile" --offline \
  --image "$XOS_IMAGE" --output-image "$XOS_INSTALLED"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$XOS_INSTALLED"
```

xsh 下运行示例。dash 下省略 `exec-file`。

```text
exec-file /usr/bin/duk /usr/share/duktape/notes.js
C4=262 D4=294 E4=330 F4=349 G4=392 A4=440 B4=494 C5=523 Hz
```

客体还验证了 JSON 解析、数组求积、`console.log` 以及语法错误和缺失文件返回 1。

## 已知限制

使用上游独立脚本环境，提供 `print`、`alert`、`console` 和 Duktape 的模块机制。
本包未引入 Node.js API、浏览器 DOM、调试服务和交互式行编辑器。已验证的入口是脚本文件。

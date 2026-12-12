# Pikchr 1.0

## 状态

`thirdparty.pikchr` 提供 `/usr/bin/pikchr`。用几行文字描述图形和箭头，就能生成
独立 SVG，或生成内嵌 SVG 和源文本的 HTML 文件。包的 SHA-256、验证状态和证据
入口见 [port.json](port.json)。

## 构建

使用 [Fossil 2.28 所附的 pikchr.c](https://github.com/drhsqlite/fossil-mirror/blob/1573b8e66e402f7d3f5cf70d37036a4ba2966edd/extsrc/pikchr.c)。
这个单文件包含 Pikchr 1.0 的版本信息、解析器、绘图程序和原生命令行入口。
[源码锁](source_lock.json) 同时记录 Fossil 的提交、Git 对象标识、Pikchr 的
`MANIFEST_UUID`、原始 C 文件和本地归档各自的 SHA-256。
[make_source.py](make_source.py) 只把校验通过的原始文件存入固定元数据的
USTAR。包内的 `LICENSE` 摘自源码开头的 Pikchr 0BSD 和 Lemon 版权声明。

已有缓存时可直接构建。要重建归档，先在仓库根目录运行以下命令。

```sh
python3 src/ports/pikchr/make_source.py .cache/xos_seed/local_ports --download
```

也可用 `--source /path/to/pikchr.c` 代替 `--download`，读取本地的上游原文件。
将 `XOS_SDK` 指向与 [glibc profile](../_local/profile.json) 匹配的 SDK 根目录，
其中包含 `manifest.json` 和 `sysroot/`。

```sh
export XOS_SOURCE_ARCHIVE="$PWD/.cache/xos_seed/local_ports/pikchr-1.0-8a43b02014.tar"
export XOS_OUT="$PWD/build/local_ports/pikchr"
python3 src/ports/pikchr/build.py
```

配方启用上游的 `PIKCHR_SHELL` 入口。[输入错误补丁](patches/0001_input_status.patch)
使输入文件打开失败时最终返回 1，保留报错信息并继续处理剩余文件。

## 安装与验证

`XOS_IMAGE` 指向空白 FAT 工作盘或使用同一 profile 的盘，`XOS_INSTALLED` 指向新盘。

```sh
profile=src/ports/_local/profile.json
pkg="$XOS_OUT/thirdparty.pikchr-1.0.xpk"
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" \
  --image "$XOS_IMAGE" --output-image "$XOS_INSTALLED"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$XOS_INSTALLED"
```

[示例](demo.pikchr) 画出两个带底色的方框和一个向右的箭头。

```text
box "XOS" fill 0xc4e8ff
arrow right 0.35
box "SVG" fill 0xffe6ae
```

在客体 xsh 运行以下命令。dash 可从每行的 `/usr/bin/` 开始输入。

```text
exec-file /usr/bin/pikchr --version
exec-file /usr/bin/pikchr --svg-only /usr/share/pikchr/demo.pikchr
exec-file /usr/bin/pikchr --svg-only --dark-mode /usr/share/pikchr/demo.pikchr
exec-file /usr/bin/pikchr --svg-only /usr/share/pikchr/broken.pikchr
exec-file /usr/bin/pikchr --svg-only /missing.pikchr
```

| 命令或输入 | 预期输出 | 退出码 |
| --- | --- | --- |
| `--version` | `pikchr 1.0 20250319161943` | 0 |
| `demo.pikchr` | 801 字节 SVG，包含 XOS 和 SVG 两个文本节点 | 0 |
| `--dark-mode` | 829 字节 SVG，使用浅色描边 | 0 |
| [语法错误示例](broken.pikchr) | 标准输出含 `ERROR: syntax error` | 1 |
| 缺失的文件 | 标准错误含 `cannot open "/missing.pikchr" for reading` | 1 |

在支持重定向的 dash 中可将结果写入文件。

```sh
/usr/bin/pikchr --svg-only /usr/share/pikchr/demo.pikchr > /demo.svg
```

保留末尾的两个换行时，示例 SVG 的 SHA-256 为
`91550d81f5f97ae27d962a13cb6b65df823902aa843a2f0778907702d805801a`。

## 已知限制

- 上游先把单个输入文件读入内存再展开图形。转换多个文件时，标准输出会依次包含各份图形。
- `--svg-only` 放在文件参数之前。没有这个选项时程序输出带 HTML 外壳的预览页。
- `--dont-stop` 沿用上游行为。遇到语法错误时会继续输出诊断并可能返回 0。
  需要利用退出状态检查图形语法时，使用上面的单文件示例。

# sbase 0.1 文本排版

## 状态

`thirdparty.sbase-layout` 提供定宽折行、制表符与空格的双向转换和行号标注。各命令分别安装在 `/usr/bin/`，
原版手册位于 `/usr/share/man/man1/`。包的 SHA-256、验证状态和证据入口见
[port.json](port.json)。

## 构建

与 [sbase 文本工具](../sbase_text/README.md) 共用一份
[上游归档](https://dl.suckless.org/sbase/sbase-0.1.tar.gz)，本地路径由
`XOS_SOURCE_ARCHIVE` 指定。[源码锁](source_lock.json) 记录归档名和 SHA-256。
`XOS_SDK` 指向匹配[本地 glibc profile](../_local/profile.json) 的 SDK 根目录。
在仓库根目录运行以下命令，选择独立的输出目录。

```sh
export XOS_OUT="$PWD/build/local_ports/sbase_layout"
python3 src/ports/sbase_layout/build.py
```

配方共用上游的 `libutf` 与 `libutil` 对象文件。
[排版补丁](patches/0001_wrap_tabs.patch) 修复窄行中重复处理制表符或多字节字符的情况，
也让 `unexpand` 越过最后一个显式制表位后跟 `expand` 一样每次前进一列。包中保留上游 MIT 许可和所用文件的独立声明。

## 安装与验证

`XOS_IMAGE` 指向空白 FAT 工作盘或已使用相同 profile 的盘，`XOS_INSTALLED` 指向新盘。

```sh
profile=src/ports/_local/profile.json
pkg="$XOS_OUT/thirdparty.sbase-layout-0.1.xpk"
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" \
  --image "$XOS_IMAGE" --output-image "$XOS_INSTALLED"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$XOS_INSTALLED"
```

以下示例在 xsh 中运行，dash 从每行的 `/usr/bin/` 开始输入。

```text
exec-file /usr/bin/fold -w 4 /usr/share/sbase_layout/weather.txt
exec-file /usr/bin/expand -t 4 /usr/share/sbase_layout/tabs.txt
exec-file /usr/bin/unexpand -t 4 /usr/share/sbase_layout/spaces.txt
exec-file /usr/bin/nl -b a -n rz -w 2 -s : /usr/share/sbase_layout/weather.txt
```

| 程序 | 预期结果，退出 0 | 同一输入的错误用例，退出 1 |
| --- | --- | --- |
| `fold` | Rain、fall、空行、Suns、hine | 改为 `-w 0`，报 `strtonum 0: too small` |
| `expand` | 与 [spaces.txt](spaces.txt) 一致，第二行有四个空格 | 改为 `-t 4,2`，报 `tablist must be ascending` |
| `unexpand` | 与 [tabs.txt](tabs.txt) 一致，每行含一个制表符 | 改为 `-t 4,2`，报 `tablist must be ascending` |
| `nl` | 依次为 `01:Rainfall`、`02:`、`03:Sunshine` | 选项换为 `-n bad`，报 `bad format` |

## 已知限制

- 默认 `fold` 按字符计数。使用 `-b` 时按字节计数，单个 UTF-8 字符比行宽更长时仍完整保留。
  宽字符和组合字符在终端中的实际列宽可能不同。
- `expand` 和 `unexpand` 默认制表宽度为 8。指定 `unexpand -t` 时也会转换行内的空格。
- `nl` 每次读一个文件。示例用 `-b a` 给空行也编号，用 `-n rz` 在行号左侧补零。

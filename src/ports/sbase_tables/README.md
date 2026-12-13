# sbase 0.1 表格与依赖排序

## 状态

`thirdparty.sbase-tables` 提供按行拼接、按键关联和依赖排序工具。各命令分别安装在 `/usr/bin/`，
原版手册位于 `/usr/share/man/man1/`。包的 SHA-256、验证状态和证据入口见
[port.json](port.json)。

## 构建

与 [sbase 文本工具](../sbase_text/README.md) 共用一份
[上游归档](https://dl.suckless.org/sbase/sbase-0.1.tar.gz)，本地路径由
`XOS_SOURCE_ARCHIVE` 指定。[源码锁](source_lock.json) 记录归档名和 SHA-256。
`XOS_SDK` 指向匹配[本地 glibc profile](../_local/profile.json) 的 SDK 根目录。
在仓库根目录运行以下命令，选择独立的输出目录。

```sh
export XOS_OUT="$PWD/build/local_ports/sbase_tables"
python3 src/ports/sbase_tables/build.py
```

[表格边界补丁](patches/0001_table_edges.patch) 让 `join` 按字段长度比较键，拒绝空分隔符，
在 `-a` 和 `-v` 下保留另一张表末尾的未匹配行。`paste` 对空分隔符执行一致的拼接，
并在关闭输入文件报错后直接返回错误状态。包中保留上游 MIT 许可和所用文件的独立声明。

## 安装与验证

`XOS_IMAGE` 指向空白 FAT 工作盘或已使用相同 profile 的盘，`XOS_INSTALLED` 指向新盘。

```sh
profile=src/ports/_local/profile.json
pkg="$XOS_OUT/thirdparty.sbase-tables-0.1.xpk"
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" \
  --image "$XOS_IMAGE" --output-image "$XOS_INSTALLED"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$XOS_INSTALLED"
```

以下示例在 xsh 中运行，dash 从每行的 `/usr/bin/` 开始输入。

[商品表](items.txt) 和[销量表](sold.txt) 都按首列的字节顺序排列。
`paste` 拼接相同行号的数据，`join` 依据首列编号匹配。第三组输入描述构建步骤。

```text
exec-file /usr/bin/paste -d , /usr/share/sbase_tables/items.txt /usr/share/sbase_tables/sold.txt
exec-file /usr/bin/join /usr/share/sbase_tables/items.txt /usr/share/sbase_tables/sold.txt
exec-file /usr/bin/join -v 2 /usr/share/sbase_tables/items.txt /usr/share/sbase_tables/sold.txt
exec-file /usr/bin/tsort /usr/share/sbase_tables/steps.txt
exec-file /usr/bin/tsort /usr/share/sbase_tables/cycle.txt
```

| 命令或输入 | 结果 | 退出码 |
| --- | --- | --- |
| `paste -d ,` | 第二行是 `10 tea,2 4` | 0 |
| `join` | 两行分别是 `1 milk 12` 和 `2 plum 4` | 0 |
| `join -v 2` | 只打印销量表里找不到商品的 `3 9` | 0 |
| `tsort steps.txt` | 每行一步，依次为 compile、link、test、ship | 0 |
| `tsort cycle.txt` | 报 `loop detected between mix and bake` | 1 |

将第二个表格路径替换为 `/missing.txt` 时，`paste` 和 `join` 均报 `fopen /missing.txt:`，
退出 1。`tsort` 读取缺失文件时退出 2。

## 已知限制

- `join` 假定输入已按键排序，默认按空白分列。上游在进程退出前保留部分已读取的行，
  适合小表。重复键可能产生多条组合记录。
- `paste` 处理逐行文本。示例中的逗号是输出分隔符，带引号的 CSV 需要其他解析器。
- `tsort` 将依赖图读入内存，用递归访问顶点。一个文件中每对名称表示前者先于后者，
  奇数个名称会报错并退出 2。检测到环时，程序仍可能输出部分顺序。

# sbase 0.1 文本工具

## 状态

`thirdparty.sbase-text` 在 `/usr/bin/` 安装六个独立程序，另附上游手册和
`/usr/share/sbase_text/fruit.csv` 示例。包的 SHA-256、验证状态和证据入口见
[port.json](port.json)。这六个命令补充了 [13 个日用工具](../sbase/README.md)
的文本处理功能，安装路径各自独立。

## 构建

将 [上游发布的 sbase 0.1](https://dl.suckless.org/sbase/) 归档放在
`.cache/xos_seed/local_ports/`。[源码锁](source_lock.json) 的 SHA-256 与
[上游校验表](https://dl.suckless.org/sbase/sha256sums.txt) 一致。
在仓库根目录运行，`XOS_SDK` 指向与 [glibc profile](../_local/profile.json)
匹配的 SDK 目录，其中包含 `manifest.json` 和 `sysroot/`。

```sh
export XOS_SOURCE_ARCHIVE="$PWD/.cache/xos_seed/local_ports/sbase-0.1.tar.gz"
export XOS_OUT="$PWD/build/local_ports/sbase_text"
python3 src/ports/sbase_text/build.py
```

配方直接编译上游的六个命令及所需的 `libutf`、`libutil` 文件。
公共对象只编译一次，链接各程序时按用到的函数裁剪。
产物包含 XPK 和 `build_receipt.json`。包内的 `LICENSE` 与 `notices.txt` 分别保存
上游 MIT 许可和所用源码的独立声明，含 ISC 与 BSD 三条款文本。

## 安装与验证

`XOS_IMAGE` 选择空白 FAT 工作盘或相同 profile 的工作盘，`XOS_INSTALLED` 指向新的输出盘。

```sh
profile=src/ports/_local/profile.json
pkg="$XOS_OUT/thirdparty.sbase-text-0.1.xpk"
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" \
  --image "$XOS_IMAGE" --output-image "$XOS_INSTALLED"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$XOS_INSTALLED"
```

xsh 使用 `exec-file` 启动，dash 直接输入从 `/usr/bin/` 开始的部分。

```text
exec-file /usr/bin/grep -n ^apple /usr/share/sbase_text/fruit.csv
exec-file /usr/bin/sort -u /usr/share/sbase_text/fruit.csv
exec-file /usr/bin/uniq -d /usr/share/sbase_text/fruit.csv
exec-file /usr/bin/cut -d , -f 1 /usr/share/sbase_text/fruit.csv
exec-file /usr/bin/sed s/apple/plum/g /usr/share/sbase_text/fruit.csv
exec-file /usr/bin/rev /usr/share/sbase_text/fruit.csv
```

| 程序 | 预期结果 | 同一输入文件的另一种用法 |
| --- | --- | --- |
| `grep` | 第 2、3 行匹配 `apple,4` | `-c orange` 打印 0，退出码 1 |
| `sort` | 排序去重后依次为 `apple,4`、`lime,8`、`pear,2` | `-c` 检出原文件乱序，提示 `disorder` 并退出 1 |
| `uniq` | 只打印重复的一组 `apple,4` | `-u` 保留 `pear,2` 和 `lime,8` |
| `cut` | 依次输出 pear、apple、apple、lime | `-f 0` 报 `bad list value`，退出码 1 |
| `sed` | 输出中的两个 apple 都换成 plum | `-n 2p` 打印第二行 `apple,4` |
| `rev` | 每一行反向输出，首行为 `2,raep` | 改用不存在的文件时输出打开失败信息并退出 1 |

## 已知限制

- 样例采用 C locale 下逐行的普通文本文件。`cut -d ,` 按分隔符切字段，带引号或嵌入换行的
  CSV 需另用支持这类语法的解析器。`grep` 和 `sed` 的正则表达式由当前 glibc 处理。
- `uniq` 按相邻行分组。`sort` 排序时将各行保存在内存中，`-m` 在这个版本也走全量排序。
  `-c` 或 `-C` 检查顺序时逐行读取。
- `rev` 和 `cut -c` 依据 UTF-8 的字符边界处理。组合字符可跨多个码位。
  `sed` 处理文本，输入不以换行结束时可能补上末尾换行。
- 这里演示文件参数调用。所选 profile 的特性表见上文，管道和跨命令描述符传递需要独立验证。

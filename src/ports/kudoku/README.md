# Kudoku 数独求解器

## 状态

`thirdparty.kudoku` 安装 `/usr/bin/kudoku`。把九行数字依次拼为一个 81 字符
的参数，空格写成 `0` 或 `.`，程序给出第一组满足行、列与九宫约束的解。
不带参数时使用上游逐行标准输入模式。[端口登记](port.json)记录包摘要、
验证状态和证据入口。

## 构建

[上游清单](https://github.com/attractivechaos/plb/blob/ca35a7dfb2a235fa00fce58f7d1d426d69c6123a/sudoku/incoming/README)
将 Kudoku 对应到 Attractive Chaos 的 `sudoku/sudoku_v1.c`。项目按提交提供源码，
版本号 `20180628` 取 [来源锁](source_lock.json) 中提交的 UTC 日期。
只编译这份 C 文件，包内保留其 MIT 许可。将 `XOS_SDK` 指向配套静态 glibc SDK
的构建根目录，在仓库根离线运行。

```sh
export XOS_SOURCE_ARCHIVE="$PWD/.cache/xos_seed/local_ports/plb-ca35a7df.tar.gz"
export XOS_OUT="$PWD/build/local_ports/kudoku"
python3 src/ports/kudoku/build.py
pkg="$XOS_OUT/thirdparty.kudoku-20180628.xpk"
profile=src/ports/_local/profile.json
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
```

[移植补丁](patches/0001_puzzle_argument.patch)在原有精确覆盖求解程序上添加
单题参数、帮助、输入与输出检查，拒绝彼此冲突的已知数字。它还处理无解回溯
至首层的边界，并以整数乘法替换对负数的左移。宿主用上游 `sudoku/sudoku.txt`
中的 20 题对照了原程序、移植程序及 ASan/UBSan 构建，三者的批量输出逐字节一致。

## 安装与验证

用同一 profile 的工作盘离线安装，`XOS_IMAGE` 和 `XOS_NEXT_IMAGE` 分别指定
停机的输入盘和新输出盘。

```sh
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" \
  --image "$XOS_IMAGE" --output-image "$XOS_NEXT_IMAGE"
```

启动新盘后，在 xsh 用 `exec-file` 调用。dash 可直接输入从 `/usr/bin/` 开始的部分。

```text
exec-file /usr/bin/kudoku 530070000600195000098000060800060003400803001700020006060000280000419005000080079
```

正确输出为以下一行，返回 0。

```text
534678912672195348198342567859761423426853791713924856961537284287419635345286179
```

将题面首位改为 `6` 会与同列另一条线索冲突，程序报告 `no solution` 并返回 1。
输入 `/usr/bin/kudoku 123` 时报告 `expected 81 cells` 并返回 2。

## 已知限制

单题参数模式在首解处结束，不判定解的唯一性。无参数时仍按上游规则枚举
输入行对应的全部解，每题后有一空行。枚举耗时取决于题面和解的数量。

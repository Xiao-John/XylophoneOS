<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# dc2e24d2 · F31 内核启动入口与物理内存管理编译

2026-12-28。沿用 [4 个 C++ 对象的工作盘](be68bf94_f31.md)，继续到
`compile_0_2`。原系统 `a869e4fb6ef42133` 在单核 QEMU 中运行原生 GNU Make
4.4.1、G++ 16.2.0 和 GNU 汇编器。参见[增量回执](../reports/f31_core_1228/progress.json)
与[串口](../reports/f31_core_1228/compile_0_2_serial.txt)。

| 客体目标 | C++ 源码 | 运行秒数 | 对象字节 |
|---|---|---:|---:|
| `unit_04.o` | `kernel_main.cpp` | 57.972 | 39,976 |
| `unit_05.o` | `memory.cpp` | 81.717 | 203,960 |

编译两条命令和最后同步后分别复查空闲页、任务数和完成数，均回到
`[129430, 2, 0]`。检查点现在有 3 个汇编对象和 6 个 C++ 对象，剩余 21 个 C++
单元、完整内核链接和新内核组盘启动待验。

## 对照与续跑记录

[宿主检查](../../tests/f31_checkpoint_host.py)独立重放完整命令编译全部 30 个对象、
链接与组盘，复核三段 LOAD、指令改动负例和七个续跑拒绝场景。
本次客体累计九个对象执行 `x86_64-elf-objcopy --strip-debug` 后与宿主配方逐字节相同。
与初始系统相比，`console.cpp` 与 `kernel_main.cpp` 在去调试后的对象内分别有一个
16 字节构建标识，文件偏移为 4,289 和 578。将初始标识改为拟建内核的
`1efa64cbdd8b6ce1` 后，两者与对应客体对象完全相同。其他七项直接相同。

[导出器](../../tests/f31_compile_progress.py)校验冻结系统、旧阶段命令和耗时、最新
工作盘与宿主回放，记录每项初始对象在标识替换前后的对照。串口转为 LF 并删除行尾
空白，保留原始摘要。JSON 中 `${XOS_GUEST_ROOT}` 表示客体根路径。
[串口重放](../../tests/f31_compile_trace.py)按顺序接收多个增量目录，
复核前后盘身份、累计对象、各单元编译命令、父子关系、回收及返回值。

## 复验

从[原构建流程](97097abb_f31_x86_64_bios.md#复跑)延续到上一个检查点，保留相同位置参数。
在冻结源码内运行前两条，回到收录本日志的仓库根运行其余命令。
`BASE` 为本次构建的第一批检查点目录，含 `report.json` 和对应的串口日志；
`FIRST` 为同一轮第二批导出的增量目录。新构建会有不同的计时与工作盘身份。
从新的工作盘开始时，每次续跑前保存上批的回执和串口，再用导出器逐批生成增量。
首次导出省去 `--progress`，其后按序追加此前的增量目录。

```sh
python3 -B tests/f31_kernel_rebuild_guest.py "$@" --output "$OUT/kernel" --resume --stop-after compile_0_2
python3 -B tests/f31_checkpoint_host.py "$@" --kernel "$OUT/kernel" --host-nasm "$HOST_NASM" --output "$OUT/host_6.json"
cd "$REPO" || exit 1
python3 -B tests/f31_compile_progress.py --base "$BASE" --progress "$FIRST" \
  --source "$OUT/kernel_source" --system "$SYSTEM" --kernel "$OUT/kernel" \
  --host "$OUT/host_6.json" --output "$OUT/core_6"
```

在仓库根离线重放公开记录并检查乱序、重复、遗漏、既有对象变化和构建标识等负例。

```sh
python3 -B tests/f31_compile_trace.py docs/reports/f31_native_kernel_1228 \
  --progress docs/reports/f31_compile_1228 --progress docs/reports/f31_core_1228
python3 -B tests/f31_compile_trace_host.py
```

<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# f252fd28 · F31 客体编译完成内核 core 目录

2026-12-28。接续[前六个单元](dc2e24d2_f31_core_kernel_main_and_physical_memory_checkpo.md)，
从同一工作盘的 `compile_0_2` 启动单核 XOS `a869e4fb6ef42133`。
本轮使用原生 GNU Make 4.4.1、G++ 16.2.0 和 GNU 汇编器编译两个单元，
再同步到 `compile_0_3`。参见[串口](../reports/f31_core_complete_1228/compile_0_3_serial.txt)
与[逐对象对照](../reports/f31_core_complete_1228/progress.json)。

| 目标 | 源码 | 秒 | 客体对象字节 | 去调试字节 |
|---|---|---:|---:|---:|
| `unit_06.o` | `panic.cpp` | 66.355 | 45,152 | 4,256 |
| `unit_07.o` | `self_check.cpp` | 97.585 | 110,144 | 16,184 |

两条编译命令均退出 0。编译和同步后分别检查空闲页、任务、完成项，
三次均回到 `[129430, 2, 0]`。执行前一批到当前检查点的转换时仅使用一份私有工作副本。
当前复用同步后的盘继续构建，公开材料只收录回执和串口。

## 比对

两个新对象去除调试信息后，分别与初始系统和独立宿主完整配方的对应对象
逐字节相同。至此，`src/kernel/core` 目录的八个 C++ 对象和初始三个汇编对象
均已在 XOS 内生成。累计 11 个对象与宿主完整配方在去除调试信息后全部一致。
与初始系统比对时，沿用前次记录的两处构建号替换，其他字节相同。

宿主重放全部 30 个对象和组盘配方，检查 LOAD、指令变更负例及七项断点拒绝。
当前客体进度为 **8/27 个 C++ 单元**，下一项为 `compile_1_0` 的
`src/kernel/runtime/tasks.cpp`。客体整核链接、新内核组盘和重启仍待执行。

## 复验

沿用上批冻结源码和位置参数。前两条在冻结源码根运行，其中 `OUT`、`HOST_NASM`
与原构建相同。导出时 `BASE`、`FIRST`、`OUT/core_6` 必须来自同一次续跑历史。
命令中的 `REPO` 是收录本记录的仓库。导出的串口规范化为 LF 并去除行尾空白，
保留原始串口摘要。JSON 中 `${XOS_GUEST_ROOT}` 表示客体根路径。

```sh
python3 -B tests/f31_kernel_rebuild_guest.py "$@" --output "$OUT/kernel" --resume --stop-after compile_0_3
python3 -B tests/f31_checkpoint_host.py "$@" --kernel "$OUT/kernel" --host-nasm "$HOST_NASM" --output "$OUT/host_8.json"
cd "$REPO" || exit 1
python3 -B tests/f31_compile_progress.py --base "$BASE" --progress "$FIRST" --progress "$OUT/core_6" \
  --source "$OUT/kernel_source" --system "$SYSTEM" --kernel "$OUT/kernel" \
  --host "$OUT/host_8.json" --output "$OUT/core_8"
```

在仓库根离线复核已发布串口、连续工作盘与累计对象。

```sh
python3 -B tests/f31_compile_trace.py docs/reports/f31_native_kernel_1228 \
  --progress docs/reports/f31_compile_1228 --progress docs/reports/f31_core_1228 \
  --progress docs/reports/f31_core_complete_1228
python3 -B tests/f31_compile_trace_host.py
```

<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# AArch64 间接分支目标处的抢占

2026-12-27，Apple Silicon，macOS 27.3（26C62），GICv3，CNTV 10 ms。
以下各组都使用一个虚拟 CPU、512 MiB 内存和 AArch64 原生程序。

## 发现与复现

[最初的失败](files_failure_serial.log)中，Xsh 已跑完按需分页的 wait_word。
准备打开 fork 测试程序时，PID 8 的 Files 被报告为 `invalid_user_return`，
随后打开文件返回 -7。该次记录没有保存被拒的 SPSR，不能仅靠这份日志确定是哪一个位。

[独立探针](../../../tests/fixtures/aarch64/indirect_preemption.cpp)循环执行
`blr x9`、`br x10`、计数和 `ret`，每 65536 次核对计数，至少跨越 64 个时钟 tick。
它由普通 SDK 编译，运行中无需打开其他文件。在原版系统上连续三次被终止，宿主均返回
126。[首次运行](indirect_original_1.log)中可以看到真实启动、终止和回收。

## 对照

| Apple 客体 | 构建条件 | 观察 |
|---|---|---|
| `9b40b19ae8fe217f` | 原版 | [普通进程被终止](indirect_original_1.log) |
| `08b1e9e4eb7e9e23` | 原版加[诊断输出](diagnostic_only.patch) | [在 BLR 的目标处中断](indirect_diagnostic_1.log)，状态为 `0x20000800`，随即被终止 |
| `80ffc222f84fb604` | 同一诊断，加返回校验修复 | [31 次现场](indirect_fixed_diag.log)中有 12 次在 BLR 目标处，19 次在 BR 目标处，程序正常返回 |
| `114787866495cdef` | 去掉诊断的交付构建 | [同一个 ELF](branch_runs.json) 3 次冷启动、20 次常驻运行全部返回 0，最后收到 Files 同步应答 |

两个诊断构建的输入哈希只在 `task_backend.hpp` 有差异。交付构建与修复后的诊断构建
只相差 `exceptions.cpp` 中的临时输出。[现场摘要](report.json)绑定源码、镜像和 ELF。
两份诊断的中断来源均为 9，即 AArch64 EL0 IRQ。此时用 ELR 和 SPSR 判断被中断的现场。
IRQ 日志同时列出的 ESR 与 FAR 可来自更早的同步异常。

| 探针指令 | 下一条执行位置 | 实测 SPSR_EL1 |
|---|---|---|
| `0x40000058 blr x9` | `0x40000068 br x10` | `0x20000800` |
| `0x40000068 br x10` | `0x4000006c add x11, x11, #1` | `0x20000400` |

指令语义见 Arm 的 [BLR](https://www.scs.stanford.edu/~zyedidia/arm64/blr.html)、
[BR](https://www.scs.stanford.edu/~zyedidia/arm64/br.html) 和
[SPSR_EL1](https://arm.jonpalmisc.com/latest_sysreg/AArch64-spsr_el1)。
当前校验保留 NZCV 和两位 BTYPE。静态断言枚举这 64 种组合，逐一叠加其余 58 个位，
另测越界 PC、非对齐 PC 和越界 SP。

## 复跑

先运行 `make smoke_xew`，也可以在仓库根目录单独运行以下命令。

```sh
tmp=$(mktemp -d)
export XEW_INSTANCE="$tmp/instance"
python3 build/xew_guest/sdk/xos_cxx.py tests/fixtures/aarch64/indirect_preemption.cpp -o "$tmp/indirect.elf"
build/xew import "$tmp/indirect.elf" indirect
build/xew exec indirect
build/xew start
build/xew exec indirect
build/xew stop
```

交互 [Xsh 原始串口](fixed_serial.log)同时记录新探针、按需分页 fork 和服务资源回收。
在两块临时工作盘上另各执行了 150 次 `filetest`。原版加诊断和交付构建均完成，
两边均回到 121296 个空闲页、3 个任务、0 个完成记录。

QEMU virt 使用单独构建与工作盘。[最初的串口](virt_trace_off_serial.log)在故障后
缺少一条可以由 supervisor 关闭的生命周期日志。新的验收同时核对
[进程身份和内核资源](virt_checked_serial.log)。完整命令与结果见
[工作记录](../../work_log/6b608a78_aarch64_el0_indirect_branch_preemption.md)。

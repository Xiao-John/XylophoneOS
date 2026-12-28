<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# AArch64 EL0 indirect branch preemption

2026-12-27，`codex/xew_apple_silicon`，从 `5a074997` 的 AArch64 返回校验开始。
[异常返回契约](../contracts/aarch64_virt.md#时间与异常返回) ·
[复现、原始输出和现场对照](../reports/aarch64_indirect_preemption/README.md)

## 故障与修复

在 XEW 独立包验收中，Apple 客体 `9b40b19ae8fe217f` 有一次在 Files 打开
按需分页 fork 探针时终止了 Files。原始串口只确认 PID 8 触发 `invalid_user_return`，
当时没有寄存器记录。为定位校验条件，另用普通独立 ELF 连续进行间接调用与跳转。
原版三次都在程序完成前杀死子进程，宿主返回 126。

在独立诊断构建中给 EL0 IRQ 加入 SPSR、SP、ELR 采样，看到 `0x20000800` 与 BLR
目标地址吻合。原实现只允许 NZCV。修复后诊断构建还捕获了 BR 目标上的
`0x20000400`，共 31 次现场，探针成功。交付构建去掉采样。
`src/kernel/arch/aarch64/task_backend.hpp` 保留硬件保存的两位 BTYPE，
继续检查 AArch64 EL0t、屏蔽位、PC 对齐和 PC、SP 上界。向量入口与返回汇编
原本即保存和恢复完整 SPSR。此次修复只涉及架构后端校验，用户 ABI 与帧布局不变。

`tests/fixtures/aarch64/return_state.cpp` 使用实际后端做编译期组合与边界检查，
由 `tests/aarch64_sdk_host.py` 调用。新探针
`tests/fixtures/aarch64/indirect_preemption.cpp` 进入共用的原生客体验收，
由复制出来的 SDK 编译。两种平台都在 Xsh 执行，核对返回值、计数标记和资源回收。

## 验证

```sh
make smoke_xew
python3 scripts/build_aarch64.py --build-dir build/xew_lab/virt --trusted-virtio
python3 scripts/build_aarch64.py --build-dir build/xew_lab/virt_maintenance
python3 tests/aarch64_boot_smoke.py --build-dir build/xew_lab/virt
python3 tests/aarch64_boot_smoke.py --build-dir build/xew_lab/virt_maintenance
python3 tests/aarch64_sdk_host.py --system build/xew_lab/virt
python3 tests/aarch64_native_smoke.py --system build/xew_lab/virt --denied build/xew_lab/virt_maintenance --output build/xew_lab/virt_checked
```

macOS 27.3（26C62），Clang 23.1.8，Swift 6.4.4。Apple VZ
`114787866495cdef` 通过六项 SDK 检查和 27 组客体检查。原先执行失败的
`demand_zero_fork` 现在完成，子进程与父进程均回收。把修复前已装入实例的
探针导出并复核，和重新编译的 ELF 同字节。该实例三次冷启动、同一代服务
连续二十次调用全部正常，停机确认同步。新旧两份独立工作盘分别在 Xsh
完成 150 次 `filetest`，资源回到起点。该负载未能单独复现首个 Files 现场。

第一次 QEMU 原生回归在安装启动阶段等不到 PID 5 的 `event=reclaimed`。
故障输出存在，Xsh 也已就绪。检查 `supervisor.cpp` 和 `runtime/tasks.cpp`
发现 supervisor 一进入用户主函数即关闭生命周期日志，`destroy_task` 仅在日志开启时
打印回收事件。测试改为保留原有的精确故障现场检查，要求 spinner 的 tick 前进，
并在停止启动演示前核对 `ps` 恰为 PID 2、7、8、9，`stats` 的任务数为 4，
完成记录为 0。任务总数在释放地址空间和槽位后才递减。停掉 spinner 后再次要求
三个服务、零完成记录。回执单独记下回收日志是否出现。用受控输入验证了额外未回收任务、
错误 PID、遗留完成记录、静止计数和缺失故障分别被拒绝。

QEMU 11.1.2 的 `virt-10.0`、Cortex-A57、GICv2，可信工作盘
`379d5648eb01a1f9` 与维护构建 `e033ff756472367c` 各通过三个固件用例。
六项 SDK 和五次启动、十四项原生检查通过。QEMU 在此验证普通 AArch64 回归，
带有 BTYPE 的实测现场来自 Apple VZ。本次没有重跑 PC 安装矩阵。

后续若再出现无效返回，先记录异常源和被拒的状态字段，按对应架构的返回契约定位。
复跑本项只需正常验收入口。诊断补丁仅用于重建上述对照。

<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XEW Apple Silicon SMP

2026-12-28，`codex/xew_apple_smp`，起点 `2b47bd81`。
[使用说明](../../tools/xew_macos/README.md) · [平台契约](../contracts/apple_virtualization.md)
· [实机与原始样本](../reports/xew_smp/README.md)

## 资源配置与启动

原来的 Swift 配置固定为 1 核、512 MiB，EFI 要求单个 GICC，EL1 只使用
CPU 0 的栈、时钟、页表注册和调度状态。现在通过 `XEW_CPUS` 和
`XEW_MEMORY_MIB` 选择每代实例的资源。默认优先使用宿主可用处理器，
上限取共享调度器可容纳的四核和 VZ 上限中的较小值。默认每核 256 MiB，
最小 512 MiB，提供 2 GiB 以内的配置。工作盘仍是独立的稀疏磁盘。

EFI 对 MADT 做边界、唯一性和跨度检查。多核时检查 FADT 的 PSCI HVC 声明。
拓扑写入已登记的 Apple 私有交接页。首次双核启动未见控制台输出，
分阶段保留启动核，观察到两个 GICR 的高半部单独读取都返回零。
改用一次 64 位读取，双核机器的 GICR_TYPER 为 0 和 0x100000110，
可按亲和标识配对并检查末帧。随后恢复完整启动路径，重建 EFI 和内核。

每个次级 CPU 在物理入口读取已清理到一致点的参数，复用高地址启动路径，
设置自己的受保护栈、TPIDR_EL1、向量、SIMD、GIC 和本地定时器。
启动核等待所有次级核心就绪，完成任务放置，持锁发布运行许可。
CPU 0 单独更新全局时钟，其他核也接收抢占中断。跨核唤醒走 SGI 1。
共享运行时沿用进程粒度调度与迁移，内核入口使用 FIFO 锁。
页表登记、切换与写入许可使用当前 CPU，用户根切换时本地刷新，
更新描述符继续使用内部共享域 TLB 失效。单个进程的线程随该进程一起调度。

## 验收方法

```sh
make smoke_xew
python3 tests/xew_host.py
python3 tests/xew_smp.py --output build/xew_smp/matrix --cpus 1 2 3 4 4 1
```

独立 SDK 构建 `tests/fixtures/xew/parallel.cpp`，通过 XEW 导入工作盘。
真实 Xsh 为每轮启动四个计算进程并逐个 wait。每个进程执行十亿次整数迭代，
一次写出 PID、结果、用户态用时、开始和结束时间。宿主同时记录整批耗时。
核对四个独立 PID、结果和退出码，检查空闲页、任务和完成记录回到基线。
独占终端先确认 Files sync，随后结束 VM，宿主按独占模式记录强停。
命令模式另行核对同步回执。宿主夹具覆盖重复、遗漏启动核、超量和错误跨度。

共享架构回归使用独立的 QEMU 构建目录。

```sh
d=build/xew_smp
python3 scripts/build_aarch64.py --build-dir "$d/virt"
python3 tests/aarch64_boot_smoke.py --build-dir "$d/virt"
python3 scripts/build_aarch64.py --trusted-virtio --build-dir "$d/work"
python3 tests/aarch64_sdk_host.py --system "$d/work"
python3 tests/aarch64_native_smoke.py --system "$d/work" --denied "$d/virt"
```

## 复核与范围

四核默认配置启动并通过 4 组宿主、6 项 SDK、36 组 Apple VZ 和 8 组独立包检查。
QEMU 单核完成 3 个固件用例和 5 次原生启动、14 项原生检查及 6 项 SDK 测试。
本轮覆盖两种 AArch64 平台。PC 继续使用原有 xAPIC 路径，本次未运行 PC 回归。

分别解压 `2b47bd81` 和本次独立包，检查包内 SHA256SUMS 与严格签名。
旧包导入 60 KiB 二进制文件，连续使用新包默认、1 核 512 MiB、4 核 2048 MiB
和旧包默认配置启动同一目录。每轮均通过管道回显、导出旧文件逐字节比对和同步停机，
三个实例文件 inode 保持。保留本地 ad hoc 签名，链接出现两条本机工具链搜索路径警告。

多核用例另在本轮构建与回归结束后按 1、4、4、1 次序复测。完整结果和测量边界见
[实测报告](../reports/xew_smp/README.md)。当前上限是共享运行时的四个 CPU 槽位，
增加槽位与同一地址空间多线程并行需分别验证。后续可优先测量进程放置不均、
内核锁竞争与空闲唤醒开销。

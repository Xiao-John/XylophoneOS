# AArch64 virt 移植与统一引导

以 [v1.8 C02、C23](../xos_plan.md) 和 [A0](../work_log/188cec61_aarch64_a0_uefi_virt.md)
为起点。首个系统平台为 QEMU virt、AAVMF、AArch64 little endian、4 KiB 页。
每个阶段分别绑定源码、工具、ELF、镜像与客体。下表定义工程与验收范围，结果见各工作记录。

| 阶段 | 交付 | 必须观察到的行为 |
|---|---|---|
| A0 | 双目标 EFI 与共享内核入口 | EL1、私有页表、启动资料和初始化数据检查 |
| A1 | 同步异常、物理页与虚拟内存 | 真实写只读页、NX 取指、保护页异常，ESR/FAR/ELR，分配、映射与回收 |
| A2 | 异常返回、通用计时器、中断及任务切换 | EL0、寄存器和线程指针、非协作任务抢占、故障隔离 |
| A3 | 原生 syscall、共享调度与 IPC、用户态 loader | supervisor 与 Files 互通，独立 ELF 启动、等待、拒绝错架构、回收 |
| A4 | 用户态设备、持久存储与 Xsh | 用工作盘操作目录、上传和运行程序、同步、重启读回、缺盘失败 |
| A5 | SDK、交付和组合回归 | 独立编译的 AArch64 程序进入客体，验证线程/TLS、VM/COW、文件持久化和冷启动，保留 PC 既有基线 |
| B1 | 双目标引导管理 | 直接 EFI、同盘选架构、A/B 选择与回退、离线核验和更新、保留 PC BIOS |
| B2 | GNU GRUB EFI | 真实 arm64-efi、x86_64-efi 菜单进入同一 XOS 加载器，选择和故障路径分别验收 |

## 双架构发行与功能对齐

AArch64 与 x86-64 同版交付、单独验收。从 1.0.0 起，发行入口执行
[双光盘验收](../releases/next_release.md)。AArch64 的独立光盘使用 UEFI、Virtio、Xsh
与原生静态应用。Apple VZ 的多核和宿主集成另有自己的测试。

后续按依赖对齐功能。为 virt 接通通用显示、输入服务和 Interactium，在 AArch64
客体完成键鼠与绘制实测。建立对应的 glibc SDK、包架构校验和 Qt 构建链，再将
Mobius、Notes、日用工具、中文输入与持久化纳入双架构产品验收。新增通用功能在设计时
同时列出两套目标的测试；缺少实现的部分逐项记录，使用各自系统与应用的摘要跟踪。

## 2026-12-27 阶段验收

验收平台固定为 QEMU TCG `virt-10.0`、Cortex-A57、单核、512 MiB、GICv2 和
AAVMF。工作构建显式启用受信 Files 驱动，恢复构建禁用工作盘 DMA。
[原生工作记录](../work_log/102f8278_aarch64_native.md)列出构建输入、实际命令与问题修复。
以下链接指向本轮[报告与串口](../reports/aarch64_native/README.md)。

| 阶段 | 已观察到的结果 | 证据 |
|---|---|---|
| A0–A1 | 两个构建各验证正常交接、错误 machine、数据损坏。高地址入口撤销低地址别名，三种权限探针、物理页生命周期、VM 和 COW 自检通过 | [工作槽](../reports/aarch64_native/boot_work.json) · [恢复槽](../reports/aarch64_native/boot_rescue.json) |
| A2 | 非协作 spinner 累积新 tick，TLS、通用寄存器、FP/SIMD 和控制寄存器跨切换保留。用户故障只终止对应任务 | [原生检查](../reports/aarch64_native/native.json) |
| A3 | IPC、ELF 拒绝、子进程等待、前台取消、后台终止、错误 SVC 和 65,536 页压力后资源恢复 | [原生串口](../reports/aarch64_native/native_serial.json) |
| A4 | 用户态 PL011 与 Files、磁盘拒绝和缺盘恢复、目录创建、离线导入、Virtio FLUSH、冷启动读回与重执行 | [工作盘记录](../reports/aarch64_native/native.json) |
| A5 | 搬移 SDK 后独立链接，实测静态 TLS、线程回收、时钟、W^X、代码缓存和七种按需分配行为。PC 另跑组合回归 | [验收摘要](../reports/aarch64_native/README.md) |
| B1–B2 | 四个独立槽位，直接 EFI 和 GRUB EFI 各 21 例，覆盖双向回退、缺失和损坏拒绝、返回固件。加上 PC 单核与四核 BIOS，共 44 例 | [矩阵](../reports/aarch64_native/boot_matrix.json) · [串口](../reports/aarch64_native/boot_matrix_serial.json) |

完整交付测试另用两种 PC 内核分别从 BIOS 单核和四核启动，
并在同一张带 PC 安装载荷的 ESP 上启动两种架构，核对安装、同步、冷启动及
损坏输入的拒绝。见[完整 ELF](../reports/aarch64_native/identical_kernel.json)和
[安装介质](../reports/aarch64_native/payload.json)。

具体操作见[引导管理](../boot_manager.md)与[SDK 示例](../e04_loader_sdk.md#在-aarch64-工作盘上运行独立程序)。
本轮覆盖的系统边界见[virt 契约](../contracts/aarch64_virt.md)。物理机、AArch64 SMP、
动态链接、完整 GNU/POSIX 环境、工具链自举、Secure Boot 和内核接管后的自动回滚
各需独立的实现与验收。

原生 ABI 与 [接口登记](../contracts/abi_registry.md) 对齐。避免在两个 ISA 上分别维护
协议和进程生命周期。应用装载、设备数据通路、文件与命令策略继续留在用户态。
扩展平台、SMP、工具链自举和上层移植各自记录实测范围。历史 x86-64 专属二进制与
执行域仅在实现对应原生 profile 后才能取得新资格。

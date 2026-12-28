# AArch64 原生运行与双架构引导验收

2026-12-27，源码 `fecad076526b672e23f5cb9d078060e97ee77916`。
[分阶段判据](../../plans/aarch64.md) · [复验命令](../../work_log/102f8278_aarch64_native.md) ·
[操作手册](../../boot_manager.md)

## 输入

| 架构 | A 槽 | B 槽 | 客体 |
|---|---|---|---|
| AArch64 | `05e73b1237a11415`，工作盘 | `3dbe700b5ac02473`，DMA 禁用 | AAVMF，`virt-10.0`，Cortex-A57，1 核，512 MiB |
| x86-64 | `0ecae54bd3606f7f`，常规 | `a3cdd633ec51da99`，关闭启动演示 | OVMF 或 PC BIOS，`pc-i440fx-10.0`，1/2/4 核，512 MiB |

[构建身份](builds.json)列出四套系统与 SDK 的摘要和工具版本。四套清单合计
3,202 份不同的构建输入，逐个与源码提交中的 Git 对象核对。两种 ARM 配置各在
另一输出目录复建，逐项核对产物和清单。运行使用 QEMU 11.1.2 TCG，
固件摘要见各 EFI 启动记录。ARM 工作槽只允许初始 Files 在 PCI 00:02.0 使用受信
Virtio DMA。ARM 和 PC 的临时 FAT32 镜像分别创建。原生时钟夹具固定为
`base=2024-01-01T00:00:00,clock=vm`，交互记录使用正常启动时钟。

## 引导与恢复

| 结果 | 回执 | 串口 |
|---|---|---|
| 直接 EFI 21 例、GRUB EFI 21 例、BIOS 2 例 | [44 项矩阵](boot_matrix.json) | [引导日志](boot_matrix_serial.json) |
| ARM 工作构建的单内核 ESP，正常交接、错架构、初始化数据损坏 | [3 项](boot_work.json) | [工作构建](boot_work_serial.json) |
| ARM 恢复构建的同三类检查 | [3 项](boot_rescue.json) | [恢复构建](boot_rescue_serial.json) |
| A0 历史内核作为 ARM 的 B 槽，PC 单内核 EFI 的单核与四核启动 | [4 项兼容检查](compat.json) | [兼容日志](compat_serial.json) |
| BIOS 使用与 EFI 逐字节相同的完整内核，A、B 槽各单核及四核 | [4 项检查](identical_kernel.json) | [完整 ELF 串口](identical_kernel_serial.json) |
| 双架构安装介质及冷启动 6 例，双成员、冲突、恢复、摘要和引用文件 7 例 | [13 项检查](payload.json) | [安装与重启](payload_serial.json) |
| PC 维护租约 9 项、持久化恢复门禁 7 项 | [维护检查](maintenance.json) | [维护串口](maintenance_serial.json) |
| PC 裸 ELF 和双成员光盘各 5 项、BIOS EDD 12 项、单盘流式安装 6 项 | [介质回归](pc_media.json) | [光盘和硬盘串口](pc_media_serial.json) |
| 既有 glibc 版 xypm 和 XPK，首次安装、重复启动、移除介质后启动 | [3 项兼容检查](xpk_compat.json) | [安装及读回](xpk_compat_serial.json) |

每种 EFI 模式中，ARM 有 10 例，PC 多一例四核启动。覆盖默认 A、菜单选 B、
命令行激活 B、返回固件、A 或 B 损坏时逆向切换、缺失 A、有效 CRC 下的错误
架构、两槽均坏和无效策略。直接 EFI 按 Esc 后要求出现加载器返回标记及固件 Shell。
GRUB 要求方向键选中 `Return to firmware` 并回到 edk2 设置界面。损坏策略与双坏槽
均须在内核接管前拒绝。两种模式均在回滚后重验原始包并逐文件检查导出内容。

[修复前串口](pc_install_before_fix.json)保留 `17f6aee4` 空盘安装被拒绝的实际输出。
修复后，启动载荷交由内置维护 worker 处理。每个用例结束后离线读取 FAT32，
核对已安装文件的摘要、恢复材料或预期缺失的路径。完整内核检查使用独立的测试
ISO，常规发行 ISO 继续使用去除调试信息的内核。

PC 单盘流式安装只向内核交接 128 字节引用。客体通过 Files 校验 41,943,373 字节
的来源文件，安装后执行，冷启动后再执行。附加的 XPK 检查使用已核验摘要的
`xos-x86_64-glibc-ghcr-smoke-v1` 历史安装器与本地包。三次启动后七个文件的
内容相同，仅第一次产生包安装事务。该项只验证旧二进制在本次 PC 系统上的本地安装，
新 SDK 构建 xypm、网络取包和发布资格另行验收。

## 运行与回归

- [原生报告](native.json)和[五次启动的串口](native_serial.json)记录 13 项检查。
  禁用 DMA 时附加工作盘的字节保持一致。受信配置缺盘时阻止写操作。正常配置下
  观察到非协作任务被抢占、IPC、故障进程回收、65,536 页压力、等待取消、线程/TLS、
  W^X、代码重写后的指令缓存同步、七种按需分配行为、正常刷盘和冷启动后重执行。
- [终端操作记录](console_serial.json)对应同一张独立工作盘。先通过 GRUB 运行
  `hello.elf` 和 SDK 编译的 `/arm/native.elf`，用 `edit` 保存 `/arm/note.txt`。
  再从直接 EFI 冷启动，先读回笔记和 `/arm/proof.txt`，随后重执行程序。两次退出前的 Virtio 队列分别完成 189/189 和
  106/106 次请求，FLUSH 分别成功 34/34 和 16/16 次。两次退出后从宿主导出的
  26 字节程序输出和 24 字节笔记均逐字节相同。
- [PC 回归](pc_regression.json)与[串口](pc_serial.json)分别记录 F22、CPU 计时、
  1/2/4 核进程生命周期和 MWH 单核、四核集成子集。MWH 的 `passed_subset` 和
  `not_run` 按原回执保留。
- [宿主检查](host.json)包含 20 个运行时套件、VMA 容量、任务容量、等待身份、
  CPU 时间、POSIX 时钟、SDK、构建许可审计、UEFI 夹具、引导包、固定文件读取和编辑器测试。命令见[工作记录](../../work_log/102f8278_aarch64_native.md)。

## 证据导出

本目录为派生证据。导出时检查原始 JSON 记录的串口和 QEMU 标准错误摘要，
按日志名或用例名把原始文本逐行存成 JSON，保留换行与终端转义序列。原始报告中
指向这些日志的摘要改由文件名关联。PC 报告按套件归组，宿主报告只抽取结果和
无宿主路径的输出。`builds.json` 内 `original_receipts_sha256` 指向仓库外的构建
目录原始回执和构建输出，`source_index_sha256` 按排序后的源码映射 JSON 计算。
本目录文件由[平铺清单](manifest.json)统一覆盖。

```sh
python3 scripts/verify_evidence_index.py docs/reports/aarch64_native/manifest.json
```

本次验收限于列出的 QEMU 机型、静态 SDK 和正常同步。AArch64 SMP、物理机、
完整 GNU/POSIX、动态链接、自举、Secure Boot 与内核接管后的自动回滚另行验收。

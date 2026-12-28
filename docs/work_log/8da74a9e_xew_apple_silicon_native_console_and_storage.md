<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XEW Apple Silicon 原生控制台与存储

2026-12-27。基线 `b2b578c5`，分支 `codex/xew_apple_silicon`。
[操作](../../tools/xew_macos/README.md) · [契约](../contracts/apple_virtualization.md) ·
[四次启动与十五组检查](../reports/xew_apple_vz/README.md)

## 从 M0 到 M2

M0 曾轮询得到 stopped。复核发现当时的 ESP 属于旧 A0。重构原生 virt 后仍在
EFI 阶段停止。通过临时 EFI 诊断程序记录本机 EFI 分配结果、ACPI、设备路径和 PCI。
Apple 内存从 `0x70000000` 起，固定分配 `0x42000000` 返回 EFI_NOT_FOUND。
独立 Apple 物理入口改用 `0x72000000`。交接保留 boot_info v1，配对的固件与内核
使用页尾私有记录。EL1 验证 W^X、栈保护、页表和高半区，36 位 PA 涵盖 64 GiB 预算。
时钟采用 EFI UTC、CNTV 和 GICv3。ECAM 上按固件启动路径剔除 ESP，
在 PCI 64 位窗口查 BAR，数据页仍用 DMA32。sys112 op12 保持字节布局。

EL0 控制台实现 VERSION_1、分离 RX/TX、完成校验、短写背压和超时复位。
最初的多端口 VZ 配置没有完成单端口 TX。切换到 serialPorts 后完整传送启动日志
及双向终端输入。Files 复用已有 Virtio block 驱动。代码分布于
`src/boot/uefi`、`src/kernel/arch/aarch64`、`src/kernel/platform/apple_vz`、
共享授权、`src/user/drivers` 及 `scripts/build_aarch64.py`。

Swift CLI 使用主队列和实际 VM delegate，保留身份锁到最后的完成回调。
VZ 自行锁定镜像和变量文件。额外锁定这些文件曾使启动失败，实测改锁机器标识后恢复。
终端恢复改用 TCSAFLUSH，避免留存 PENDIN。新实例使用同目录暂存和独占发布。
本机构建仅见 CommandLineTools 的两个缺失搜索目录链接警告。

## 实测与回归

```sh
make xew
python3 tests/xew_host.py
python3 tests/xew_macos_smoke.py --output build/xew_lab/smoke_2
python3 tests/pci_observer_host.py
python3 tests/virtio_block_host.py --sanitize
python3 tests/uefi_host.py
python3 scripts/build_aarch64.py --build-dir build/xew_lab/virt_maintenance
python3 scripts/build_aarch64.py --build-dir build/xew_lab/virt --trusted-virtio
python3 tests/aarch64_boot_smoke.py --build-dir build/xew_lab/virt_maintenance
python3 tests/aarch64_boot_smoke.py --build-dir build/xew_lab/virt
python3 tests/aarch64_sdk_host.py --system build/xew_lab/virt
python3 tests/aarch64_native_smoke.py --system build/xew_lab/virt --denied build/xew_lab/virt_maintenance --output build/xew_lab/virt_2
```

Apple Silicon macOS 27.3（26C62），Swift 6.4.4。Apple 构建 `14c52179c45bbd34`，
宿主、ESP、内核、SDK 和探针的完整摘要见实机回执。四次启动使用同一组介质，
完成目录与文件持久化、30 次初始 FLUSH、离线和冷启动双重读回，分配约 1.2 MiB。
固件与队列 ASan/UBSan、PCI observer、Virtio block 和 UEFI 主机检查通过。
virt 维护构建 `d762611e13037784`、可信构建 `6f833f23e9b1821d` 各三次启动检查通过；
SDK 5 项、原生 5 次启动 13 项均通过。未重跑整个 PC 安装和双目标管理器矩阵。

下一阶段以独立的 Virtio socket 连接用户态 agent。M2 的 Ctrl-] 和 SIGTERM 是强停，
未取得 guest shutdown 回执。网络、图形和多核未纳入本次 profile。

`tests/report_manifest_check.py` 将 XEW 目录列为 compliant。全仓另有 19 份历史清单
格式失败，逐份与 `b2b578c5` 核对字节相同。本组增量的公开路径检查通过。

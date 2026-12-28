<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XEW Apple Virtualization interface design

日期：2026-12-25

## 范围

本组将 WSX 产品名称定为 **XEW（XOS Everywhere）**，并把当前产品范围限定为
Apple Silicon macOS 宿主上的 AArch64 XOS guest。产品虚拟化后端固定为 Apple
Virtualization.framework。Intel Mac、QEMU 产品后端和 Hyper-V Gen2 不在本组范围内。

## 已完成设计

- 新增 [Apple Virtualization guest profile](../contracts/apple_virtualization.md)。
- 定义 `xew_instance_config_v1`、持久化 machine identifier 和宿主 backend 生命周期接口。
- 选择 `VZEFIBootLoader`、独立 EFI variable store、Virtio block 和 Virtio console。
- 将控制台定义为原始双向字节流，避免宿主层解释 `xsh` 语义。
- 定义未来 `agent_channel_v1`，优先映射到 Virtio socket，M0–M2 允许暂时只使用控制台。
- 将 Apple profile 与现有 QEMU virt 的 GICv2、PL011 和固定 PCI BDF 契约分离。
- 明确宿主错误域、磁盘持久化、实例 generation 和停止语义。

## 设计选择

XEW 宿主代码应是独立 macOS host 项目，采用 Swift 或 Objective-C 调用
Virtualization.framework。XOS 内核和用户态代码不依赖 Apple framework。Apple profile
需要新的 Virtio console 用户态驱动，不能把现有 PL011 QEMU 诊断服务扩展成双平台实现。

## 实际检查

- 当前 checkout：`codex/aarch64_runtime_boot_manager`。
- 当前 AArch64 修改和未提交文件属于既有进行中工作，本组只新增两个设计文档。
- 已检查 `docs/contracts/aarch64_virt.md`、`docs/contracts/block_backend.md`、
  `docs/contracts/device_authorization_v1.md` 和 ABI 登记。
- 未构建 Apple host binary，未启动 Apple Virtualization.framework，未运行 guest 资格。

## 下一步

1. 为 `apple_vz_aarch64_v1` 增加 Virtio console 设备发现和用户态驱动契约。
2. 创建最小 macOS host Swift package，只完成配置验证、EFI 启动和 console bridge。
3. 为 AArch64 guest 生成绑定的 ESP、SDK、工作盘和 host manifest。
4. 通过重启持久化和真实 `xsh` 交互后，再实现 agent channel。

## 未完成项

Apple Silicon 上的实际 Virtualization.framework VM 启动、Virtio console、Virtio block I/O、
重启持久化和 guest agent 均未验收。本文档不把 QEMU 或既有 AArch64 virt 证据
转移为 Apple profile 资格。

## 2026-12-25 · M0 配置实现

新增 `tools/xew_macos/` Swift Package 和 `scripts/build_xew_macos.sh`。

- `xew init` 通过 `VZEFIVariableStore` 创建独立 EFI variable store，并保存
  `VZGenericMachineIdentifier.dataRepresentation`。
- `xew validate` 组装 `VZVirtualMachineConfiguration`、`VZEFIBootLoader`、只读 ESP、
  可写 Virtio block 工作盘和双向 Virtio console，然后调用 `configuration.validate()`。
- 宿主 binary 使用 `com.apple.security.virtualization` entitlement 进行 ad hoc 签名。
- 本机 Apple Silicon、Swift 6.4.4、macOS 27.3 SDK 上完成 release 构建。
- 实际验证使用 `build/arm_port/aarch64/xos-uefi-esp.img` 和 16 MiB FAT16 工作盘，
  输出 `xew: configuration valid profile=apple_vz_aarch64_v1 isa=aarch64`。

这仍然是配置阶段证据。尚未调用 `VZVirtualMachine.start`，尚未验证 Apple guest 的
Virtio console 驱动、Virtio block I/O、重启持久化或 guest agent。

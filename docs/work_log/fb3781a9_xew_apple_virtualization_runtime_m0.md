<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XEW Apple Virtualization runtime M0

日期：2026-12-27

## 范围

本组把 `apple_vz_aarch64_v1` 从配置校验推进到最小宿主运行时。宿主仍限定为
Apple Silicon macOS，后端为 Apple `Virtualization.framework`。

## 实现

- `xew run <efi_esp> <efi_variables> <machine_id> <work_disk>` 复用现有配置组装路径。
- 在独立串行 dispatch queue 上创建 `VZVirtualMachine` 并调用 `start`，满足
  Virtualization.framework 对 VM 队列的调用要求。
- 启动完成后输出 profile 和 ISA，轮询 VM 状态直到 `stopped` 或 `error`。
- `stopped` 返回成功，`error` 返回真实失败，启动 completion 的 framework 错误映射为
  `virtualMachineStartFailed`。
- 控制台仍使用 `VZFileHandleSerialPortAttachment` 连接宿主标准输入和标准输出。
- README 和 Apple profile 状态同步到最小运行时已实现、客体 I/O 待资格。

## 实际验证

环境为 Apple Silicon arm64、Swift 6.4.4、macOS 27.3 SDK。

```sh
swift build --package-path tools/xew_macos --configuration debug
sh scripts/build_xew_macos.sh
```

release binary 通过 `com.apple.security.virtualization` entitlement ad hoc 签名。
使用 `build/aarch64/xos-uefi-esp.img`、临时 16 MiB 工作盘、独立 EFI variable store
和独立 machine identifier 运行：

```text
xew: instance identity initialized
xew: guest started profile=apple_vz_aarch64_v1 isa=aarch64
xew: guest stopped
rc=0
```

这证明了宿主 entitlement、配置创建、真实 `VZVirtualMachine.start` 调用和 stopped
生命周期状态轮询路径。debug binary 未签名时实际返回了 framework 的 entitlement 错误，随后
使用签名 release binary 重跑通过。

## 未完成与边界

- 本次 guest 很快进入 stopped，尚未证明 XOS 启动横幅或 Virtio console 双向字节流。
- 尚未证明 Virtio block 真实读写、`sync`、重启持久化或 guest agent。
- 尚未加入 graceful/force stop 命令和信号处理。
- 本记录不把 QEMU virt 的 PL011 或既有 AArch64 资格转移到 Apple profile。

## 下一步

先检查该 ESP 在 Apple profile 下停止的原因，并实现 XOS 用户态 Virtio console
设备发现和驱动服务。随后重新运行同一 host binary，取得可重复的 `xsh>` console
证据，再进入工作盘 I/O 和 agent channel。

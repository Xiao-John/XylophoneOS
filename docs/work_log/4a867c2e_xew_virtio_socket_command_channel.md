<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XEW 命令、Files 交换和真实进程结果

2026-12-27，`codex/xew_apple_silicon`，基线 `add86573`。
[用户命令](../../tools/xew_macos/README.md) · [通道契约](../contracts/apple_virtualization.md#13-命令通道) ·
[Apple 实机记录](../reports/xew_agent/README.md)

## 设计与实现

- Apple profile 由主机是否提供唯一的现代 Virtio socket 确定启动方式。
  交互保留 Xsh。命令模式只启动 Files、xew_agent 和 console，消除后台 Xsh
  首次写盘与命令结束同步之间的竞争。启动任务选择在 `runtime/tasks.cpp`。
  初始 agent 无 supervisor 身份，持有独立普通 Files 会话和一级创建额度。
- `platform/apple_vz/pci.cpp` 验证 PCI 身份。沿用 sys112 op12 按首代身份认证，
  没有新增 syscall。EL0 console 和 socket 共用 `virtio_stream*.hpp` 的现代 PCI
  发现、复位和 split queue；socket 在 `virtio_socket.cpp` 管理 3 条队列、
  CID、STREAM credit、传输复位与超时。未确认完成的描述符保留设备所有权直到复位。
- `src/user/services/xew_*` 用小端 XEW1 解析有界帧。子程序由原生 ELF 装载器启动，
  非阻塞交替排空两个管道并回收 wait 状态。输出溢出继续排空，超时和 wait 失败
  停止会话。导入走 Files replace/sync。与 Xsh 共用三个 xypm 恢复标记检查。
- `tools/xew_macos` 的 Swift listener 先注册再启动 VM。宿主只接受当前 VM
  一条连接，核对响应类型、长度、顺序和进程字段。正常交付前等待 shutdown 同步回执，
  随后 VZ stop。强停或超时记录未确认。宿主导出在同目录暂存并独占改名。
  `scripts/build_xew.py` 预置 demo 和 hello，保留既有实例内容。

## 验证

```sh
make xew
python3 tests/xew_host.py
python3 tests/xew_macos_smoke.py --output build/xew_lab/m3_1
python3 tests/uefi_host.py
python3 tests/pci_observer_host.py
python3 tests/virtio_block_host.py --sanitize
python3 scripts/build_aarch64.py --build-dir build/xew_lab/virt_maintenance
python3 scripts/build_aarch64.py --build-dir build/xew_lab/virt --trusted-virtio
python3 tests/aarch64_boot_smoke.py --build-dir build/xew_lab/virt_maintenance
python3 tests/aarch64_boot_smoke.py --build-dir build/xew_lab/virt
python3 tests/aarch64_sdk_host.py --system build/xew_lab/virt
python3 tests/aarch64_native_smoke.py --system build/xew_lab/virt --denied build/xew_lab/virt_maintenance --output build/xew_lab/virt_3
```

macOS 27.3（26C62）、Swift 6.4.4、SDK 27.3，Apple 客体 `c6edebb1dac097a4`。
签名、虚拟化 entitlement、源码、工具、系统和 SDK 绑定通过。Clang ASan/UBSan
固件、队列、协议和 Swift 帧分片、导出竞态通过。24 次命令和 4 次交互启动共 22 组检查，
含 20 个部署前拒绝输入。EL0 子进程验证设备、派生和镜像能力均被拒，
共享文件由下次命令及交互 Xsh 各读回一次。最大 61440 字节文件比较一致。
运行中 SIGTERM 返回 143，真实 30 秒期限返回 125，两次均未宣称同步。
交互工作盘最终实际分配 1425408 字节。

`supervisor_host_test.cpp` 按 [fc2a2d8a](fc2a2d8a_userland_file_cache_writes_and_xsh_batching.md)
的 Darwin 参数加 ASan/UBSan 通过 15 组；UEFI、PCI 和 Virtio block 宿主回归通过。
QEMU virt 可信配置 `a30534fc1924b984`、维护配置 `565b629a6378df10` 各通过 3 个
固件启动用例，重建与 SDK 5 项、原生客体 5 次启动 13 项通过。
本阶段未重跑 PC 安装矩阵。XEW 两份实机记录均通过平铺清单核对，全仓另有 19 个
旧格式错误，逐份与 `b2b578c5` 的清单字节一致。增量公开路径检查通过。

当前每条命令独占一次启动。交互 Xsh 仍需手动 sync 后强停。
下一步将同一 Virtio socket 的递增请求序列用于可复用的宿主实例，并验证暂停、
恢复、并发拒绝和关闭回执。

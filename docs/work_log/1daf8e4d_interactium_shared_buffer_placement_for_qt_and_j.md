<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# 1daf8e4d · Qt 和 JavaScriptCore 共用进程时的绘图缓冲放置

2026-12-28。ClarkE 加入 Qt 阅读器后，JavaScriptCore 在 Qt 初始化前已保留
VM 区尾部的一段地址。首次打开 Interactium 的共享缓冲映射返回 `-113`。
[客户端契约](../contracts/mobius_multiwindow.md)与[实测](../reports/mobius_shared_placement_1228/README.md)。

[原生 SDK](../../src/user/include/xos/interactium_client.hpp)的默认行为仍为指定单地址。
客户端可传入有界的候选数，先检查数量、对齐、首尾地址。只有 `grant_map` 明确
返回地址不可用时，才尝试下一个 64 KiB 区段。每次使用同一授权、句柄和截止时间。
[Qt QPA](../../src/ports/qt6/qpa/qxos.cpp)选择 16 个位置，覆盖最高的 1 MiB。
到达末尾仍失败时走原有关闭路径。无新增系统调用或服务消息。

## 原生测试

使用 `629d6522` 的源码，含放置修正 `18465c52`。工具为 x86_64-elf GCC 16.2.0、
NASM 3.02、QEMU 11.1.2，单核，512 MiB。系统 `35ff13c00e50b27b`。
以下命令取全新构建路径。

```sh
export XOS_QMP_TRANSPORT=pipe
python3 -B scripts/build.py --quiet-demos-on-launch
python3 -B tests/kernel_initialization_host.py
python3 -B scripts/build_mobius_multiwindow_probe.py --sdk build/sdk --output build/check_qpa
python3 -B tests/mobius_multiwindow_guest.py --system build --fixture build/check_qpa --output build/placement
```

[客体程序](../../tests/fixtures/mobius_multiwindow.cpp)在地址冲突后核对原进程数据哨兵、
最后一个位置的占用与释放。单地址冲突和 16 个位置全部占用时检查句柄、会话和
重新申请结果。数量为零、超出上限或末端越界的请求被提前拒绝。22 项检查全部通过。
相同客户端及夹具输入另用 `python3 -B tests/interactium_admission_host.py --output build/host_qpa`
完成 20 项普通与 sanitizer 检查、7 项严格编译。内核链接检查覆盖两项成功和 20 项拒绝。

首次客体已通过三个新用例。后续旧用例中，子程序的 `MOBIUS_STALL_READY` 插在
装载器的 `pid=` 与 `24` 之间。测试现用调度前由内核发布的启动和地址空间两条
记录确认唯一 PID。用原字节重放，并在装载器输出的 46 个边界插入标记皆通过。
去掉内核记录、两个 PID 不同、重复记录及父 PID 为零均被拒绝。

## Qt 产品测试

用 `python3 -B tests/mobius_desktop_snapshot.py --stage appearance_qpa --output "$SRC"`
重建 `38de958045f6ca9190be448588123d21d6a61a1a`，再按
[配色复现](35decc51_mobius_persistent_appearance_and_live_qt_session.md)从构建系统开始，
加载等待上限设为 1200 秒。Qt 6.8.3 Widgets，系统 `f99e426bba660ee4`。
逐项核对 3,305 份系统输入及四个 ELF 各 431 份输入。三包盘的 157 个文件、
三次会话的 13 帧、共享上传、设置回读和退出资源均通过。旧的 `appearance`
树保留原先的 QPA 输入。ClarkE 的 `clarke_qpa` 快照仅向 `files` 树叠加这两处
产品修正，阅读器的页面线程、绘制和退出单独验收。

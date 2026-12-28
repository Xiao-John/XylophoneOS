<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XEW 常驻命令实例与退出记录

2026-12-27，`codex/xew_apple_silicon`，基线 `5cc1d63b`。
[用户操作](../../tools/xew_macos/README.md#让多条命令复用同一台-vm) ·
[契约](../contracts/apple_virtualization.md#14-常驻命令会话) · [实机证据](../reports/xew_resident/README.md)

## 接通的行为

`tools/xew_macos` 的 Swift CLI 可以前台 serve 或后台 start。主机等待首个 ping，
同一虚拟机、同一 STREAM 按序处理多条命令。每次启动有新的 generation。
Unix 本机连接按锁内机器身份寻址，双向核对 uid，原文件和导出目标均由调用 CLI 操作。
状态机在 VZ 主队列上串行处理 pause、resume、stop，暂停时先恢复再同步停止。
中断命令、主动强停和连接断开均保留未确认语义。受管启动的 last-exit 使用私有原子记录，
在启动前写入 incomplete，避免意外中断后显示上一代成功结果。

`virtio_socket.cpp` 允许空闲等候，收到首字节后继续使用有限期限。
`xew_agent.cpp` 在程序完成后先同步 Files 再返回，保留既有 30 秒程序期限、
单个请求上限和 XEW1 布局。交互 Xsh 仍独占自己的会话。未增加 syscall 或宿主共享目录。

## 复现和结果

```sh
make smoke_xew
python3 tests/aarch64_sdk_host.py --system build/xew_lab/virt
```

Apple Silicon macOS 27.3（26C62），Swift 6.4.4，SDK 27.3。Apple 客体
`9b40b19ae8fe217f` 在不同目录重建后系统清单和产物逐个相同。五项 SDK、
ASan/UBSan 与 Swift 协议夹具、真实 VZ 的 26 组检查全部通过。
常驻与冷启动比较均使用同一工作盘，五次 hello 调用中位数分别为 109.88 和
744.82 毫秒。另一次运行分别为 198.37 和 1115.79 毫秒。单次启动连续 74 个程序
均有对应的回收日志。曾另跑 140 次 hello，全部收到预期输出。

测试覆盖空闲 50.537 秒后复用、两个独立实例、暂停和恢复、活动命令并发拒绝、
等待进程主动中断、强停、宿主 SIGKILL 后遗留 socket、跨代拒绝，以及恢复后的正常停机。
本轮实测包含 [M4](4a867c2e_xew_virtio_socket_command_channel.md) 的命令和交互回归。
默认 QEMU SDK 检查另跑五项通过，原可信和维护两套构建均重新核过输入绑定。
未重跑 PC 安装矩阵。Swift 链接仍有两条本机 CommandLineTools 搜索目录警告。

下一步可将签名 CLI、只读 ESP、工作盘初始内容和必要声明组合为可移走的本地包，
验证解包后的首次启动与实际磁盘分配。

增量路径检查为 PUBLIC_READY。两处 DOUBTFUL 已逐行核对，均为控制端点和测试根据
运行时 uid、设备号与 inode 生成的临时路径。三个 XEW 证据目录清单通过，
全仓 19 项历史格式问题与前一轮逐项相同。

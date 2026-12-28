<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XEW 常驻命令会话

2026-12-27，Apple Silicon，macOS 27.3（26C62），Swift 6.4.4，客体
`9b40b19ae8fe217f`。以 1 vCPU、512 MiB、同一份只读 ESP 和独立的 FAT32 实例运行。
[回执](report.json)包含 26 组检查及各轮输入身份。[操作与复跑](../../../tools/xew_macos/README.md)

## 同一工作盘运行 `xew exec hello`

| 调用方式 | 5 次耗时（毫秒） | 中位数（毫秒） |
|---|---|---:|
| 每次启动 VM | 681.61、744.82、786.27、715.00、761.44 | 744.82 |
| 复用已就绪的 VM | 224.19、106.15、109.88、109.83、174.03 | 109.88 |

计时从创建 macOS CLI 子进程前到收到输出并核对返回码后。按次启动包含启动和同步停机，
常驻在 ping 成功后计时，启动与最终 stop 单独执行。两组均包含每次创建、装载、运行、
回收 XOS 程序及同步 Files。样本取自一次本机回归，负载随同时进行的其他工作变化。

## 运行证据

- [同一 VM 串口](resident_serial.log)只有一次内核入口。PID 4–77 各有一条启动和一条回收，
  包括真实故障、输出超限和双流输出。完整 60 KiB 二进制跨重启比较一致。
- 一台独立实例在另一台运行命令时空闲 50537 毫秒。再次 ping 使用原 generation 和
  XEW1 序号 2。暂停后拒绝命令，恢复后下一次程序使用序号 3。暂停中 stop 已同步。
- `resident` 回执记录在途强停、客户进程断开和宿主被 SIGKILL 后各自的
  `last-exit`。旧 generation 不能停止后来的实例。留下的 socket 在重启时回收。
- [正常命令](execute_probe_serial.log)、[信号](running_sigterm_serial.log)、
  [超时](process_timeout_serial.log)与 4 次交互启动的原始输出一并保留。
  交互日志按主机与客体分存，命令跟踪含主机与串口两路。

本目录只在根清单中保存日志哈希。回执去掉同目录日志的互引哈希，保留源码、构建输入、
工具、外部二进制、未归档输出流和介质的摘要。复跑使用 `make smoke_xew`。

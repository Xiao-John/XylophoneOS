<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XEW 命令与文件实测

2026-12-27，Apple Silicon，macOS 27.3（26C62），macOS SDK 27.3，Swift 6.4.4。
客体 `c6edebb1dac097a4` 在 Apple Virtualization.framework 上运行，1 vCPU、512 MiB。
[回执](report.json)保留 24 次命令启动、4 次交互启动、22 组检查和 20 个创建前拒绝用例。
[复跑方法](../../../tools/xew_macos/README.md)

| 证据 | 核对的行为 |
|---|---|
| [普通子进程](execute_probe_serial.log) | 4 个独立 PCI 身份，Files、xew_agent、console 共 3 个初始进程，子进程回收后同步并停止 |
| [运行中 SIGTERM](running_sigterm_serial.log) | 已启动自旋子进程，强停返回 143，同步未确认 |
| [真实超时](process_timeout_serial.log) | 30 秒客体期限，宿主返回 125，同步未确认，下一次 ping 成功 |
| [首次交互](terminal_serial.log) | 自动创建、整行输入、同步、Ctrl-] 和终端恢复 |
| [Xsh 读回](install_serial.log) | 进入 Xsh 后读到命令程序写入的 proof.txt，继续验证任务、IPC、故障和回收 |
| [SDK](execute_serial.log) · [重启](restart_serial.log) | 复制 SDK 构建的独立程序、TLS、按需分页、工作盘持久化 |

命令通过真实 Virtio socket，未打开跟踪时逐字节核对 stdout 和 stderr。
普通程序收到 EOF，独立写入两个管道，分别输出 24576 字节，返回 -7。
另验中英文参数、空参数、正常 42、真实 fault、缺失程序、超限输出、
61440 字节跨启动往返、空文件覆盖、独占宿主导出和 xypm 恢复拦截。

三个跟踪文件包含宿主事件和客体串口。交互日志按宿主与串口分存。
回执移除同目录日志的互引哈希，统一由本目录根清单校验。
外部工具、构建输入、镜像、探针和未归档的输出流摘要仍在回执中。

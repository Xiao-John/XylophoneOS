<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XEW Apple Silicon 实机记录

2026-12-27，macOS 27.3（26C62），Apple Silicon，Swift 6.4.4。
客体 `14c52179c45bbd34` 在 Virtualization.framework 上使用 1 CPU、512 MiB、
单端口 Virtio console、只读 ESP 和一张稀疏 FAT32 工作盘。

[验收回执](report.json)记录 4 次实际启动和 15 组检查。每次启动分别保存
`*_serial.log` 客体字节和 `*_host.log` 宿主事件。

| 启动 | 实际操作 | 退出 |
| --- | --- | --- |
| [terminal](terminal_serial.log) | 自动创建、控制终端整行输入、demo 返回 42、运行中重复启动被拒、终端恢复 | Ctrl-]，130 |
| [install](install_serial.log) | 抢占、IPC、寄存器、ELF、前后台任务、故障和回收，创建目录、同步 | SIGTERM，143 |
| [execute](execute_serial.log) | 离线装入独立 ELF 后运行 SDK、TLS、按需分页及拒绝用例，写入并同步 proof.txt | SIGTERM，143 |
| [restart](restart_serial.log) | 同一机器标识、变量文件和工作盘冷启动，先读回 proof.txt 再重新执行程序 | SIGTERM，143 |

四次均由宿主强停。同步由 XOS 返回，另检查设备 FLUSH 和离线文件内容。
本目录保留 M2 当时的日志与回执。回执从测试输出去掉同目录日志的互引哈希，
由单一根清单覆盖。外部二进制、输入源码、SDK、磁盘和系统身份的摘要保留在回执中。
复跑见 [XEW](../../../tools/xew_macos/README.md)。

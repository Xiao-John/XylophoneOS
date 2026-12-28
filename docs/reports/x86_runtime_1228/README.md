<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# PC BIOS 默认构建与 Linux 应用复验

2026-12-28，源码 `0cb760a5aaa846cd9f09c51b945d12cb75911bfe`，系统
`ac661b51ec46d17a`。实际核对 3,307 项源输入和 362 件产物。
[复建命令与早期失败](../../work_log/f8063f9d_primary_bios_runtime_and_pinned_qemu_regression.md)。

| 项目 | 实测 |
|---|---|
| 默认 `make smoke` | QEMU 11.1.3，10 组共 79 项。含 LLDB 源码断点、三张启动叶表、进程容量、文件、持久化、满盘、libc、512 与 2,048 MiB 工作盘 |
| 进程和存储压力 | 65,536 页压力请求后回滚稳定。十轮资源读数均为 `[129312, 5, 1]` |
| 原生图形和调度 | 单核多窗口与共享缓冲 22 项。四核分别观测到 1,744、2,080、2,080、2,080 字节的中断分发栈使用量 |
| 单核和四核 MWH | 每档 68 项执行域、175 个页视图撤销点、30 项 Linux 进程和 18 项相同 ELF 的 Ubuntu 对照 |
| 两个 Linux X11 顶层窗口 | 每档八帧指定区域 RGB 摘要均与对应 Ubuntu Xvfb 一致 |
| 独立四核严格检查 | 一次 TLB 等待超时，原映射保留，重试恢复，严格判定失败。随后四个用例重跑 83 次更新全部首次成功 |

[runs.json](runs.json) 记录原始清单、工具、回执标识和各段的偏移及长度。
[系统串口](smoke.log.gz) 与 [应用串口](applications.log.gz) 解压后按字节切分。
在仓库根运行 `python3 -B tests/x86_runtime_evidence.py`，核验目录清单、串口边界、
压力回滚、进程与撤销语义、Ubuntu 对照和严格失败的恢复经过。
断点、内存、屏幕像素需要按日志在实际虚拟机中复测。

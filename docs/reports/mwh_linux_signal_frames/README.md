# MWH F13-C2 本地 glibc 信号验收

执行源 `e6d240aca4e1aef7d020263b206f7ec43540079e`，系统和 SDK build
`417038f52f0ba1e6`。两组通过 Xsh 的 exec-driver 运行同一锁定 glibc
消费者。归档报告和串口从各次本地运行逐字节复制，运行身份与输入摘要在各自报告。

| 配置 | 动态套件 | 信号递送与返回 | 回收基线 | 证据 |
|---|---:|---:|---|---|
| 1 CPU | 11/11 | 5/5 | 129329 / 3 / 1 | [报告](guest_1.json) · [串口](guest_1.serial.txt) |
| 4 CPU | 11/11 | 5/5 | 129328 / 3 / 1 | [报告](guest_4.json) · [串口](guest_4.serial.txt) |

两个客体均观察到递送序列 `10,10,10,12,12` 和返回序列 `10,10,12,10,12`。
夹具检查进程定向发送、屏蔽与解除屏蔽、挂起合并、嵌套处理函数和一次性处理函数。
修改过的用户 RAX、MXCSR 与信号掩码在 rt_sigreturn 后生效。每项回到本组的
空闲页/任务/完成项基线。pthread 回归沿用原有用例及判据。

本地使用 QEMU 11.1.2。固定工具链客体及同一信号 ELF 的 Linux 对照由
[PR #643 的 CI](https://github.com/Xiao-John/XylophoneOS/pull/643/checks) 提供独立回执。
接口和未验范围见[契约](../../contracts/mwh_linux_signal_frames.md)与
[工作记录](../../work_log/812b39d7_mwh_linux_signal_frames.md)。

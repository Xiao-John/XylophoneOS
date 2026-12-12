# MWH F13-C4 · SA_RESTART 与 futex 等待

本地执行源 `dade24ba9b841813c776df1d22a9aef10537dc3c`。CI 执行合并树
`454b12b25fbde6a91a40a969b8636032bf7218ce`，与执行源 Git 树一致。
系统与 SDK build 均为 `a277ef300ef74cae`，两端的 SDK 清单和探针 ELF 分别绑定到对应报告。
[CI 运行](https://github.com/Xiao-John/XylophoneOS/actions/runs/48940767777)的归档
`16602069812` 经 SHA-256 与 ZIP CRC 核对。原始归档 SHA-256 为
`ee25b0218b40d5c5b2be048c7a6aebb4f8d2930886fa7f6181ec5a6e23f10199`。

| 环境 | 动态套件 | 原生回归 | 空闲页 / 任务 / 完成项 |
|---|---:|---:|---|
| 本地 1 CPU | [13/13](dynamic_1.json) | 未运行 | 129328 / 3 / 1 |
| 本地 4 CPU | [13/13](dynamic_4.json) | 未运行 | 129327 / 3 / 1 |
| CI 1 CPU | [13/13](ci_dynamic_1.json) | 39/39 | 129328 / 3 / 1 |
| CI 4 CPU | [13/13](ci_dynamic_4.json) | 32/32 | 129327 / 3 / 1 |

每个动态用例退出后回到表中资源基线。四组动态套件均有七次 SIGUSR1 递送和
七次 rt_sigreturn，四次重启现场。各线程的地址、TID 与实际入队数据见
`restart_evidence` 和[四核串口](ci_dynamic_4.serial.txt)。
同一个 CI 探针 ELF 在 Linux 的官方 glibc 和 loader 上得出相同六组返回值。
[Linux 对照](ci_restart_linux.txt)

| 试验 | 信号次数 | XOS 实际入队 | 结果 |
|---|---:|---:|---|
| PLAIN，未设重启标志 | 1 | 1 | -4，EINTR |
| REPEAT，两次重启后普通 wake | 2 | 3 | 0 |
| CHANGED，WAIT_BITSET 处理期间改字 | 1 | 1 | -11，EAGAIN |
| RELATIVE，WAIT 相对超时 | 1 | 1 | -4，EINTR |
| ABSOLUTE，WAIT_BITSET 绝对超时 | 1 | 1 | -4，EINTR |
| EDIT，处理函数改写 RIP 和 RAX | 1 | 1 | 37 |

宿主 ASan/UBSan 通过。许可审计在既有 `tests/f25_wait_handshake_model.py`
缺少 SPDX 标识处失败。[宿主日志](host.txt) · [许可日志](license.txt)

[语义边界](../../contracts/mwh_linux_signal_frames.md) · [复现命令](../../work_log/878bb563_mwh_futex_restart.md)

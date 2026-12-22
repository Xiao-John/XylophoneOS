# MWH F13-C6 · 可中断期限等待验收

本地执行源 `56df2acb33bc7902830a617471a379540d2b9f98`。CI 执行合并树
`617760c5271289117e50cd9814e1024edf6e33a1`，与执行源 Git 树一致。
系统与 SDK build 均为 `475c3356556c86d9`，两端的 SDK 清单和探针 ELF 分别绑定到对应报告。
[CI 运行](https://github.com/Xiao-John/XylophoneOS/actions/runs/48943306277)的归档
`16604475342` 经 SHA-256 与 ZIP CRC 核对。原始归档 SHA-256 为
`296bf1a25f002ba3ac02bd2a838e58640e6af8f5f1d7a6334fde8d679f569f7f`。

| 环境 | 原生套件 | 动态套件 | 长休眠实测 | 空闲页 / 任务 / 完成项 |
|---|---:|---:|---:|---|
| 本地 1 CPU | [7/7](native_1.json) | [17/17](dynamic_1.json) | 60.00 s | 129328 / 3 / 1 |
| 本地 4 CPU | [7/7](native_4.json) | [17/17](dynamic_4.json) | 60.01 s | 129327 / 3 / 1 |
| CI 1 CPU | [42/42](ci_native_1.json) | [17/17](ci_dynamic_1.json) | 60.00 s | 129328 / 3 / 1 |
| CI 4 CPU | [35/35](ci_native_4.json) | [17/17](ci_dynamic_4.json) | 60.00 s | 129327 / 3 / 1 |

本地原生选跑七个等待用例，CI 执行默认单核和四核集成矩阵。新原生用例通过
已到期期限保留 token、到期返回 73、重复提交拒绝、普通字 wake 不命中、
无限期限中断和代理退出回收。四核 CI 实际观察到 CPU 0 为 CPU 3 所属线程
领取 kind=3 期限等待，同一 TID 随后在 CPU 3 取得 kind=1 运行现场。
[四核原生串口](ci_native_4.serial.txt)

四套动态用例逐项恢复资源基线。短相对休眠和两种绝对时钟均实际入队。
设置 SA_RESTART 的四个独立 pthread 各有一次入队、一次等待中断和成对的
SIGUSR1 递送及返回。相对 nanosleep 和 clock_nanosleep 返回 EINTR 且
写回小于 60 秒的正余额，绝对休眠保留原输出，错误输出指针返回 EFAULT。
[四核动态串口](ci_dynamic_4.serial.txt) · [同一 CI ELF 的 Linux 对照](ci_sleep_linux.txt)

长休眠是 XOS 单独执行的 `sleep_probe long`，要求一条实际入队记录、
单调时长至少 60 秒和正常退出。Linux 对照覆盖普通到期、参数错误及四项中断。
这些结果验证受控等待和 Linux 休眠子集。同进程并行、线程取消以及微信本体
仍待独立验收。

[宿主日志](host.txt)含 ASan/UBSan、SDK 清单、执行域表和 AArch64 编译检查。
[许可审计](license.txt)在既有 `tests/f25_wait_handshake_model.py` 缺少 SPDX
标识处失败。[契约](../../contracts/mwh_context_deadlines.md) ·
[复现命令](../../work_log/1524f0a6_mwh_interruptible_deadlines.md)

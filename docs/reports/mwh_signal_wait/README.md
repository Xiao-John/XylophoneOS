# MWH F13-C10 · 同步信号等待预跑

收尾时保留的局部预跑。系统与 SDK 来自 #650 执行源 `234fee0f`，
build `01d5bc6e6a9ec819`。本轮用该 SDK 单独构建候选 broker，
[原始构建回执](preflight_native.json)中的 13 个输入摘要均与本提交文件核对。
本目录记录提交前的针对性运行，完整组合系统验收以独立 CI 结果为准。

| 探针 | XOS 单核 | XOS 四核 | 同 ELF 的 Linux 对照 |
|---|---|---|---|
| [初版](preflight_first_source.c.txt) | [通过](preflight_first_1.serial.txt) | [通过](preflight_first_4.serial.txt) | [通过](preflight_linux_first.serial.txt) |
| [提交版](../../../tests/fixtures/mwh/sigwait_probe.c) | 未本地运行 | [通过](preflight_stale_4.serial.txt) | [通过](preflight_linux_stale.serial.txt) |

初版 ELF SHA-256 为 `88e5cccab7b6e25ec2cf66400baf021e56ff08178501238842f71a77ae711b35`。
提交版在发送晚到信号后增加调度窗口，ELF SHA-256 为
`905fa8ac55082b380b18ba2bd5302ff85fcd88af3decd596c13b4c2cfe882226`。
Linux 使用 QEMU 中的 Debian 6.12.117，沿用锁定的 Ubuntu glibc 和 loader。

三份 XOS 串口均由提交版解析器回放。每份记录 16 次 rt_sigtimedwait，
6 次期限入队和 4 次等待捕获。计时线程的第二次等待已超时，运行时收到
晚到的被屏蔽信号，下一次轮询领取该信号。SIGUSR2 进入处理函数时返回
EINTR。单核、四核预跑后空闲页、任务、完成项分别恢复至
129328/3/1、129327/3/1。另见[宿主检查](host.txt)。

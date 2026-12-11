# MWH F13-C2 · Linux 信号帧与处理函数返回

范围为基于 F13-C1 的 Linux x86-64 signal frame、syscall 返回点递送及 rt_sigreturn。
依赖草稿 PR #637 的 sys128 op21–23。Linux 策略与 wire 翻译由 MWH broker 负责。

协作占用：主 agent 负责 `linux_threads.cpp/.hpp`、`broker.cpp`、MWH 构建接入、线程宿主回归、专项
契约、本记录及串行验收。frame agent 只负责新增 `src/user/mwh/linux_signal_frame.cpp/.hpp`。
fixture agent 只负责新增 `tests/fixtures/mwh/signal_probe.c`、现有输入构建与动态验收 runner。

# MWH F13-C2 · Linux 信号帧与处理函数返回

范围为基于 F13-C1 的 Linux x86-64 signal frame、syscall 返回点递送及 rt_sigreturn。
依赖草稿 PR #637 的 sys128 op21–23。Linux 策略与 wire 翻译由 MWH broker 负责。

协作占用：主 agent 负责 `linux_threads.cpp/.hpp`、`broker.cpp`、MWH 构建接入、线程宿主回归、专项
契约、glibc 夹具、本记录及串行验收。frame agent 负责新增
`src/user/mwh/linux_signal_frame.cpp/.hpp`。独立审查核对现场转换和队列边界。
验收 agent 负责现有输入构建和动态 runner 的信号接入。

## 实现与边界

用户态 broker 在系统调用返回点领取待递送的普通信号，准备 Linux x86-64
signal frame。glibc restorer 陷入 rt_sigreturn 后，broker 以当前 token
恢复该线程最内层活跃帧。帧格式、掩码、挂起和限制见
[信号契约](../contracts/mwh_linux_signal_frames.md)。新增代码使用 Apache-2.0，
沿用原 Ubuntu 运行库与 CRT，公共 XOS ABI 沿用 #637。

审查确认锁定 glibc 对高位 sa_flags 作 64 位符号扩展。broker 接受精确
符号扩展和零扩展，存储时统一成 32 位。达到活跃帧上限时继续扫描可终止
进程的动作。两项均有宿主回归。应用经 rt_sigreturn 成对离开处理函数。

## 构建与验收

本地执行源 `e6d240aca4e1aef7d020263b206f7ec43540079e`，系统/SDK build
`417038f52f0ba1e6`，2765 项构建输入与该 Git 树逐项匹配。使用 Python
3.12.15、GCC 16.2.0、Binutils 2.47.20260726、NASM 3.02 和 QEMU 11.1.2。

```sh
python3 scripts/build.py --output-dir "$SIGNAL_SYSTEM"
python3 tests/mwh_dynamic_guest.py --system "$SIGNAL_SYSTEM" --inputs "$MWH_INPUTS" --thread-inputs "$MWH_THREAD_INPUTS" --signals --output "$SIGNAL_GUEST_1" --cpus 1
python3 tests/mwh_dynamic_guest.py --system "$SIGNAL_SYSTEM" --inputs "$MWH_INPUTS" --thread-inputs "$MWH_THREAD_INPUTS" --signals --output "$SIGNAL_GUEST_4" --cpus 4
python3 tests/mwh_linux_threads_host.py --sanitize
python3 tests/mwh_context_frames_host.py --sanitize
python3 tests/abi_doc_consistency.py
python3 scripts/license_audit.py --build "$SIGNAL_SYSTEM"
```

单核、四核各 11 项通过。每组实际递送 5 次并返回 5 次，其中 SIGUSR2
嵌套于 SIGUSR1。夹具检查 SI_USER/SI_TKILL、普通信号合并与解除掩码、
SA_RESETHAND，以及应用编辑用户帧后的 RAX、MXCSR 和掩码。动态回归各有
两次真实 glibc pthread。页/任务/完成项精确回收。宿主 sanitizer 和 ABI
检查通过。完整许可证检查仍在主线已有 `tests/f25_wait_handshake_model.py`
缺 SPDX 处停止。Xsh 以 exec-driver 显式授予构造权，Dash 无对应入口。

首个 [CI 48788152586](https://github.com/Xiao-John/XylophoneOS/actions/runs/48788152586)
在准备输入阶段收到 HTTP 404，客体和 Linux 对照尚未进入。当时
security.ubuntu.com 上的 libc6 与 libc6-dev 旧版本地址均已返回 404。
后续提交改用 20261209T000000Z 的 Ubuntu 官方快照。四个归档的精确字节数
和 SHA-256 均独立下载复核通过，输入 ELF、头文件、CRT 版本和锁定摘要沿用。
正式固定工具链重跑记录见 [PR #643 的检查](https://github.com/Xiao-John/XylophoneOS/pull/643/checks)。
本地资格仍绑定 URL 改动前的执行源码，原始报告见
[证据目录](../reports/mwh_linux_signal_frames/README.md)。

异步捕获、已经 park 的等待中断、备用栈、实时信号、非局部处理函数退出、
完整进程生命周期与微信实际执行属于后续范围。

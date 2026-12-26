# MWH F13-C6 · 可中断期限等待

开发基线为 #646 的 `4a8a1c57`。本组负责 sys128 可选期限等待、SDK、MWH 休眠策略、
单次领取与权限测试、Linux 和 XOS 动态试验、契约及回执。先登记 ABI，再实现机制。
验收包括长于请求 watchdog 的无地址等待、普通到期、信号先领取、剩余时间写回、
不重启休眠、代理退出及资源回收。

## 实现及验证边界

先以 `4099750e` 登记 op27 和 op28 以及 op26 的新捕获类型。每线程沿用原有等待
槽。期限等待独立于字地址，不占用 FIFO 字等待序号。统一的入队路径在检查通过后
注销请求 watchdog，切换等待代次，计时器和中断只能领取一次。旧 query 保持格式。
共享 ABI、SDK、执行域内核代码、普通及线程 SDK 构建描述同步更新。

MWH 用户态在原子字等待和 sleep 中共用受检期限转换。Linux 35/230 的输入在陷入时
复制，输出只在相对休眠实际受到信号递送时写入。相对休眠余额取自用户态准备
递送时的单调时钟。丢弃的中断继续等待原截止时刻。范围为单调时钟及实时时钟
采样转换、传统信号帧和当前同进程单 CPU 调度。等待期间的墙钟跳变和线程取消
留待专项测试。见[期限等待契约](../contracts/mwh_context_deadlines.md)。

原生夹具检查查询形状、兼容和权限、过期期限保留 token、重复消费、字唤醒无关性、
到期交付 73、无限等待中断与代理退出。宿主覆盖入队前和入队后、错误时间、
旧内核能力缺失和信号被丢弃后的原期限。动态探针使用锁定的 glibc，先验证正常
到期及坏输入，再以两个 Linux 调用、四个不同 pthread 分别验证中断和输出。
独立长休眠子命令要求完整的 60 秒单调时长、一条成功入队诊断和正常回收。

## 复现

系统执行源 `56df2acb33bc7902830a617471a379540d2b9f98`，系统与 SDK build
`475c3356556c86d9`。本地 Python 3.12.15、QEMU 11.1.2、GCC 16.2.0、
binutils 2.47.20260726、NASM 3.02。输入使用既有脚本导出的锁定 Ubuntu 2.35
运行库、头文件及 CRT。构建与客体验收串行执行。

```sh
python3 tests/mwh_linux_threads_host.py --sanitize
python3 tests/mwh_context_frames_host.py --sanitize
python3 scripts/build.py --output-dir build/mwh_deadlines_v1_system
c++ -std=c++20 -Wall -Wextra -Werror -Isrc/shared/include tests/mwh_execution_domain_table_test.cpp -o build/mwh_deadline_domain_table
build/mwh_deadline_domain_table
for cpus in 1 4; do
    python3 tests/mwh_execution_domain_guest.py --system build/mwh_deadlines_v1_system \
        --output "build/mwh_deadlines_v1_native_$cpus" --cpus "$cpus" \
        --case word_normal --case word_timeout --case word_interrupt_first --case word_wake_first \
        --case word_delay_timeout --case word_delay_interrupt --case word_delay_broker_exit
done
for cpus in 1 4; do
    python3 tests/mwh_dynamic_guest.py --system build/mwh_deadlines_v1_system \
        --output "build/mwh_deadlines_v1_dynamic_$cpus" --cpus "$cpus" --signals --async-signals \
        --inputs build/mwh_signal_snapshot_inputs --thread-inputs build/mwh_signal_snapshot_thread_inputs
done
python3 scripts/license_audit.py --build build/mwh_deadlines_v1_system
```

本地另按 `tests/kernel_smoke.py` 的 COMMON_FLAGS 和 include 顺序执行
`clang++ --target=aarch64-none-elf`，公共内核 8 个 C++ 文件和两份改动的
公共头独立编译通过。SDK 清单核对 v6 查询、kind=3 以及 v4、v5 旧长度。
完整线程 SDK 独立导出和另一架构启动未运行。

本地单核与四核原生各 7/7，动态各 17/17，长休眠分别实测 60.00 和 60.01 秒。
系统清单 2769 项源码逐项核对执行源，校验两个 CPU 设置的原生 14 项、动态
21 项源码、SDK 清单、ISO、探针 ELF 与资源恢复。宿主 ASan/UBSan、ABI 文档
与执行域表测试通过。完整许可审计仍停在基线 `tests/f25_wait_handshake_model.py`
缺失 SPDX 标识。后续接入 pause 与 rt_sigsuspend 的单次掩码切换和等待。

固定 QEMU 11.1.3 的 [CI](https://github.com/Xiao-John/XylophoneOS/actions/runs/48943306277)
通过原生单核 42/42、四核 35/35 和动态各 17/17。四核原生观测到 CPU 0 领取
owner CPU 3 的期限等待。CI 与本地分别在 Linux 运行各自的同一份休眠 ELF，
核对常规到期、相对余额、绝对输出不变和写回错误。CI 原始归档、合并树、
报告源码摘要及串口均已核对。[验收报告](../reports/mwh_interruptible_deadlines/README.md)

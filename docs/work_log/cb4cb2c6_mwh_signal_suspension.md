# MWH F13-C7 · pause 与 rt_sigsuspend

开发基线为 #647 的 `3e24c6d5`。本组负责 MWH 用户态信号等待、临时掩码、
Linux 和 XOS 真实 glibc 探针、宿主边界测试与验收。复用 F13-C6 的无限期限；
验证已有待处理信号、挂起后的进程和线程定向信号、屏蔽与恢复、SA_RESTART
行为、提交失败回滚、被丢弃的中断与回收。

## 实现与边界

在代理内串行切换掩码、检查 pending 和登记无限期限等待。真实递送时，
信号帧保存挂起前的掩码，运行掩码按临时值构造。通知失效时用原先复制的
临时掩码重新等待，重新登记失败恢复旧值后复查可递送项。达到八层活跃帧时
新的挂起返回 EAGAIN。见[信号契约](../contracts/mwh_linux_signal_frames.md)。

## 复现

执行源 `3bbb62916d6091872394bf5f3fa6143f1480999b`，系统与 SDK build
`51e30fb9a8d2c95a`。本地 Python 3.12.15、QEMU 11.1.2、GCC 16.2.0、
binutils 2.47.20260726、NASM 3.02。使用已锁定的 Ubuntu glibc 2.35
运行库与匹配的头文件和 CRT。构建与客体验收串行执行。

```sh
python3 tests/mwh_linux_threads_host.py --sanitize
python3 tests/mwh_context_frames_host.py --sanitize
python3 scripts/build.py --output-dir build/mwh_suspend_v1_system
for cpus in 1 4; do
    python3 tests/mwh_dynamic_guest.py --system build/mwh_suspend_v1_system \
        --output "build/mwh_suspend_v1_dynamic_$cpus" --cpus "$cpus" --signals --async-signals \
        --inputs build/mwh_signal_snapshot_inputs --thread-inputs build/mwh_signal_snapshot_thread_inputs
done
python3 scripts/license_audit.py --build build/mwh_suspend_v1_system
```

本地系统清单 2770 项源码和动态套件 22 项源码逐一比对 Git。宿主 ASan/UBSan、
ABI 文档、单核与四核动态各 18/18 通过。各用例结束后空闲页、任务和完成项恢复。
完整许可检查仍停在已有的 tests/f25_wait_handshake_model.py 缺少 SPDX。
本地另在 QEMU 中启动 Debian Linux 6.12.117，以同一份单核探针和锁定的 loader、
libc 验证三种场景。CI 使用各自构建的相同 ELF 执行 Linux 对照。

固定 QEMU 11.1.3 的 [CI](https://github.com/Xiao-John/XylophoneOS/actions/runs/48944256019)
通过原生 42/42 和 35/35，动态各 18/18。每组均有两次实际阻塞和四次成对递送。
[报告与局限](../reports/mwh_signal_suspension/README.md)。下一步针对 F10 中实际
出现的带条件双队列唤醒检查原子性和重启后入队。

## 四核回放修复

b366db72 的[复跑](https://github.com/Xiao-John/XylophoneOS/actions/runs/48945126289)
在四核 pthread 用例失败。程序成功退出，两个短写片段之间恰有首次跨核恢复记录。
原解析器在该份串口上复现缺失标记。现仅在完整结果行和下一次 write / writev
进入行之间匹配该格式的恢复记录。加入 [原件与回放](../reports/mwh_signal_output_replay/README.md)，
本地 Python 3.12.15 通过实际 pthread 证据检查和五个损坏反例，在 CI 客体运行前
同步执行。复跑保留完整测试范围和原始输出。此变更只涉及验收与回执。

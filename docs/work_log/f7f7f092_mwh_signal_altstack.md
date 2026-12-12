# MWH F13-C5 · 备用信号栈

开发基线为 #645 的 `0a02a43f`。本组负责用户态备用栈登记、帧布局、嵌套与恢复，
锁定 glibc 探针、宿主边界测试、动态客体验收、CI 与契约。复用 sys128 现场和
目标复制操作。验收包括 SA_ONSTACK 与 SA_RESTART 联用、线程隔离、旧栈查询、
SS_AUTODISARM、嵌套返回和只读栈失败回收。

## 实现与边界

`linux_signal_frame.cpp` 和 `linux_threads.cpp` 以 24 字节栈描述和 op22 的实际 RSP
处理登记、动态查询、栈上保护和恢复。uc_stack 保存进入前的配置，嵌套物理范围
另在 broker 的活动帧上保留。使用 SA_ONSTACK 时首次切换到栈顶，嵌套时保留
red zone 并向下分配。沿用 Linux 传统 FXSAVE 帧和每线程八层限制。备用栈范围
限制在受控用户窗口，实际帧写入时核对映射。

`altstack_probe.c` 使用锁定 Ubuntu glibc 的 sigaltstack、sigaction、raise 与真实
pthread。检查隔离、栈上修改、嵌套、SS_AUTODISARM、普通栈回退、有效与无效的
uc_stack 编辑。额外 XOS 用例在只读映射上触发写帧失败，要求状态 139、处理函数
尚未开始，以及下一次普通目标正常启动。扩展 `restart_probe.c` 的 ALTSTACK 分项
同时设置 SA_RESTART 和 SA_ONSTACK，要求处理函数两度在备用栈上执行。

动态运行器与输入脚本为每个增量探针分别校验源码、头和 CRT、编译参数、运行库、
构建收据、ELF 与 Linux 对照。宿主测试还检查输入/输出重叠、旧值复制失败、
窗口溢出、嵌套 red zone 及栈底越界零写入。语义依据及与 Linux 的适用范围见
[信号帧契约](../contracts/mwh_linux_signal_frames.md)。

## 首次执行与 Linux 差异

执行源 `8d2b4128e419b00cdb093e537a11c03824eafa6a`。本地 QEMU 11.1.2、Python 3.12.15、
GCC 16.2.0、binutils 2.47.20260726、NASM 3.02。系统与 SDK build
`ede9597e85a056dd`。

```sh
python3 tests/mwh_linux_threads_host.py --sanitize
python3 tests/mwh_context_frames_host.py --sanitize
python3 scripts/build.py --output-dir build/mwh_altstack_v1_system
for cpus in 1 4; do
    python3 tests/mwh_dynamic_guest.py --system build/mwh_altstack_v1_system \
        --output "build/mwh_altstack_v1_dynamic_$cpus" --cpus "$cpus" --signals --async-signals \
        --inputs build/mwh_signal_snapshot_inputs --thread-inputs build/mwh_signal_snapshot_thread_inputs
done
python3 scripts/license_audit.py --build build/mwh_altstack_v1_system
```

本地单核和四核动态各 15/15，每次退出后资源回到基线。核对系统清单全部 2768 项
源码和动态回执中的 20 项源码、两份增量探针 ELF、系统 ISO 和 SDK 清单。宿主
ASan/UBSan 通过。完整许可审计受基线 `tests/f25_wait_handshake_model.py`
缺失 SPDX 标识阻断。后续推进独立于代理请求 watchdog 的可中断定时等待。

首轮 [CI 48941606760](https://github.com/Xiao-John/XylophoneOS/actions/runs/48941606760)
运行合并树 `dcad9623b5395c7bc53d2bd7500a7a1129d72d63`。原生用例及 Linux 重启探针通过，
备用栈对照在编辑 uc_stack 后以 50 退出。该轮 CI 在 XOS 动态用例前中止。
原始归档 `16602094125` 的 SHA-256 为
`74b31c0bb266ea4af56b2bde251939952488c0b145a2fa916faa1e6f51cb8608`。原报告和失败的 Linux 输出见
[失败回执](../reports/mwh_signal_altstack/ci_8d2b4128_failed.json)、
[探针输出](../reports/mwh_signal_altstack/ci_8d2b4128_altstack_linux.txt)。

在 QEMU TCG 的 Debian 6.12.117+deb13-amd64 上使用本地已构建的同一探针和锁定
loader、libc 复现 50。拆开编辑路径后看到在普通备用栈内返回保留原地址，从普通
线程栈返回应用新地址。对照 [v6.12 x86 返回顺序](https://github.com/torvalds/linux/blob/v6.12/arch/x86/kernel/signal_64.c#L239-L249)
与 [v6.8](https://github.com/torvalds/linux/blob/v6.8/arch/x86/kernel/signal_64.c#L240-L252)
后按实际对照环境修正：使用 restorer 的 RSP 校验 uc_stack，再恢复 GPR。
宿主和真实探针分别强制检查两个场景，另保留无效大小的拒绝。修正后本地 Linux
复测通过。该排查使用临时 initramfs，仅作定位，正式 Linux 对照绑定 CI 回执。

## 退出诊断交错

修正返回顺序后的执行源 `590f0d9e8a81bdeac134b31475e6b03338e2d1a0`，build
`24e259b2029113e1`。单核前 13 项通过，包含备用栈探针的 32 次栈操作和 9 组
递送/返回。随后只读备用栈触发的目标和启动器退出码均为 139，broker 向控制台
逐字符输出诊断值期间，启动器插入了退出日志，严格的坏帧标记检查失败。
[失败报告](../reports/mwh_signal_altstack/local_590f0d9e_failed.json)与
[串口](../reports/mwh_signal_altstack/local_590f0d9e_failed.serial.txt)逐字节保留。
`launcher.cpp` 将共享诊断函数的前缀、整数和换行合成单次受限写入，
原有退出码、标记和资源检查继续生效。

## 重新验收

最终执行源 `162946c11a47253716fa003ca4145bc72384e262`，系统和 SDK build
`29d7b23ebcba72b9`，本地工具版本与首次执行相同。

```sh
python3 tests/mwh_linux_threads_host.py --sanitize
python3 tests/mwh_context_frames_host.py --sanitize
python3 scripts/build.py --output-dir build/mwh_altstack_v3_system
for cpus in 1 4; do
    python3 tests/mwh_dynamic_guest.py --system build/mwh_altstack_v3_system \
        --output "build/mwh_altstack_v3_dynamic_$cpus" --cpus "$cpus" --signals --async-signals \
        --inputs build/mwh_signal_snapshot_inputs --thread-inputs build/mwh_signal_snapshot_thread_inputs
done
python3 scripts/license_audit.py --build build/mwh_altstack_v3_system
```

本地 1/4 CPU 和固定 QEMU 11.1.3 [CI](https://github.com/Xiao-John/XylophoneOS/actions/runs/48942436034)
动态各 15/15。CI 原生 39/39 和 32/32，Linux 同 ELF 重启和备用栈对照均通过。
每套动态用例逐项恢复资源基线。再次核对本地 2768 项源码、两端报告中的
20 项源码、CI 合并树及归档摘要。宿主 ASan/UBSan 通过，完整许可审计仍停在
同一既有文件。下一组验证期限到达和信号竞争，以及 SA_RESTART 下的休眠语义。
[验收报告及失败证据](../reports/mwh_signal_altstack/README.md)

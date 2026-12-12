# MWH F13-C4 · futex 信号重启

基线为 #644 的 `53bc3771`。本组负责 MWH 用户态等待与信号帧、宿主测试、锁定
glibc 探针、动态客体与 CI 验收，以及相关契约和运行证据。复用 sys128 op17、
op22–26。设计和验证围绕两个时点展开，分别为入队前存在可递送信号、已登记的
等待被信号领取。处理函数应能查看和编辑系统调用恢复现场。

## 行为和验收设计

`SA_RESTART` 的适用范围按 [Linux futex 等待路径](https://github.com/torvalds/linux/blob/v6.8/kernel/futex/waitwake.c#L653-L681)
和 [x86 信号返回现场](https://github.com/torvalds/linux/blob/v6.8/arch/x86/kernel/signal.c#L218-L235)
确定。无超时等待可将 SYSCALL 入口保存在用户帧中。显式超时的等待在 handler 路径
得到 EINTR。已被领取但信号动作转为忽略时，保留原始期限重新入队。

- 宿主测试通过真实 broker 走完入队前中断、构帧和返回，并核对丢弃信号时的原期限。
- `restart_probe.c` 以单个带标签的 syscall 指令发起等待，处理函数核对 RIP、RAX、
  地址、操作、期望值、超时参数与 bitset。运行器逐个地址比对实际 park 和调用数，
  逐个 TID 比对捕获和重启，确认应用返回以及七组配对的递送和返回。
- 持续集成将同一份探针交给锁定 Ubuntu loader 和 libc 在 Linux 运行，核对六个
  分项和总结果。XOS 双配置独立构建和运行探针。

## 本地复现

执行源 `dade24ba9b841813c776df1d22a9aef10537dc3c`。本地 QEMU 11.1.2、Python 3.12.15、
GCC 16.2.0、binutils 2.47.20260726、NASM 3.02。系统与 SDK build
`a277ef300ef74cae`，系统清单 2767 项源码逐一核对 Git 字节。

```sh
python3 tests/mwh_linux_threads_host.py --sanitize
python3 tests/mwh_context_frames_host.py --sanitize
python3 scripts/build.py --output-dir build/mwh_restart_v1_system
for cpus in 1 4; do
    python3 tests/mwh_dynamic_guest.py --system build/mwh_restart_v1_system \
        --output "build/mwh_restart_v1_dynamic_$cpus" --cpus "$cpus" --signals --async-signals \
        --inputs build/mwh_signal_snapshot_inputs --thread-inputs build/mwh_signal_snapshot_thread_inputs
done
python3 scripts/license_audit.py --build build/mwh_restart_v1_system
```

本地单核和四核动态套件各 13/13，每次退出后空闲页、任务和完成项回到启动基线。
宿主 ASan/UBSan 通过。许可审计在基线 `tests/f25_wait_handshake_model.py`
缺少 SPDX 标识处失败。探针针对本实例的普通 futex 等待。其他阻塞系统调用的
重启策略、备用信号栈、线程取消及微信应用运行仍待推进。

固定 QEMU 11.1.3 的 [CI](https://github.com/Xiao-John/XylophoneOS/actions/runs/48940767777)
通过原生 39/39、32/32 和单核、四核动态各 13/13。Linux 同一探针对照通过。
核对 CI 合并树、报告中的源码摘要、对照输出和每一组基线，动态报告及原始串口
逐字节归档。[验收报告](../reports/mwh_futex_restart/README.md)

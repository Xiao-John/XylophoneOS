# MWH F13-C3 异步信号

开发基线为 #643 的 6834fef7。范围为活受控线程的运行现场捕获及已登记的字等待中断。
交付以实际 glibc 程序的无 syscall 计算线程、已登记 futex 等待和单独回收验收为准。

- 主 agent 负责共享 ABI/SDK、通用请求记录、原生字等待竞争夹具、契约、CI、
  汇总和串行构建验收。
- 内核 agent 负责 x86_64 的 execution_domain.inc 与 tasks.cpp。
- broker agent 负责 src/user/mwh/ 下现有消费者与 tests/mwh_linux_threads_host.py。
- 夹具 agent 负责 tests/fixtures/mwh/signal_probe.c 与 tests/mwh_dynamic_guest.py。

## 实现和复核

sys128 op24–26 增加可选能力发现、按原生 TID 请求捕获以及区分事件来源的接收。运行
现场在调度点保存完整 GPR 与 FPU，已登记的字等待与 wake、超时及映射失效共享内核
完成路径。字等待被中断后由 MWH broker 写入 Linux `EINTR`。运行现场沿用原值，处理
函数和 `rt_sigreturn` 复用已有 Linux 信号帧。

初版 `3804dd2e` 构建成功，随后复核发现一处远端回唤窗口。broker 已发布完成但
所属 CPU 尚未写入结果时，新的捕获请求会被拒绝。`71e87e58` 允许针对已发布完成的
当前等待代次排队，由所属 CPU 先写入原结果，再捕获现场。新增原生夹具在完成一次
捕获后立即再次调用请求，并记录每条命令的实际捕获类型。初版客体 CI 随更新取消。

## 执行命令

实际执行源 `71e87e58a4587f0d9f828f7e2a20def84ae40ad3`。本地 QEMU 11.1.2、Python
3.12.15、GCC 16.2.0、binutils 2.47.20260726、NASM 3.02。系统和 SDK build
`1fb34047279c6cb2`，系统清单 2765 项源码摘要与执行源 Git 树逐项一致。

```sh
python3 scripts/build.py --output-dir build/mwh_async_signals_verified_system
python3 tests/mwh_linux_threads_host.py --sanitize
python3 tests/mwh_context_frames_host.py --sanitize
c++ -std=c++20 -Wall -Wextra -Werror -Isrc/shared/include tests/mwh_execution_domain_table_test.cpp -o build/mwh_async_domain_table
build/mwh_async_domain_table
for cpus in 1 4; do
    python3 tests/mwh_execution_domain_guest.py --system build/mwh_async_signals_verified_system \
        --output "build/mwh_async_signals_native_$cpus" --cpus "$cpus" \
        --case word_interrupt_first --case word_wake_first
    python3 tests/mwh_dynamic_guest.py --system build/mwh_async_signals_verified_system \
        --output "build/mwh_async_signals_dynamic_$cpus" --cpus "$cpus" --signals --async-signals \
        --inputs build/mwh_signal_snapshot_inputs --thread-inputs build/mwh_signal_snapshot_thread_inputs
done
python3 scripts/license_audit.py --build build/mwh_async_signals_verified_system
```

许可审计在既有 `tests/f25_wait_handshake_model.py` 缺少 SPDX 标识时失败，报错已归档。
Linux 自动重启、非执行域等待、实时信号与同进程并行仍待专项验收。

## 客体结果

本地 1/4 CPU 原生重点用例各 2/2，动态各 12/12。锁定工具链 CI 原生 39/39 和
32/32，动态各 12/12，并使用同一 CI ELF 在 Linux 上运行对照。四核原生 CI 实证
跨 CPU 领取字等待，以及其后的 owner CPU 运行现场捕获。测试报告及串口逐字节保留。
归档源、系统和 SDK 身份、Linux 对照与资源基线见[验收报告](../reports/mwh_async_signals/README.md)。

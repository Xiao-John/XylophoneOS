# MWH F13-C8 · futex 条件更新与双队列唤醒

开发基线为 #648 的 `b366db72`。本组负责 F10 轨迹中的 FUTEX_WAKE_OP_PRIVATE、
受控字比较交换和双队列唤醒、SDK 与普通 Linux 等待策略、原生及 glibc 探针、
失败与资源回收验证。先登记独立的查询和操作。覆盖受控运行时的等待领取，
并联合检查 SA_RESTART 后重入等待的真实线程。

## 机制与证据边界

F10 原始轨迹共 4008 次 futex 入口，10 次 FUTEX_WAKE_OP_PRIVATE 均为 OR 0、
按旧值与零比较不等、计数 1 与 2147483647。见[采样材料](../reports/mwh_f10_trace/)。
分步执行单字 CAS 和两次 wake 可能被超时或领取打断。先在 `eab43a72` 登记
op29、op30，再按[受控字更新](../contracts/mwh_word_updates.md)实现原子事务。
角色、映射和 token 先校验，沿用原 FIFO 和调度代次。普通与线程 SDK 均声明
独立 v7。Linux 编码和重试在 broker 侧完成。

最初预编译引用 limits.h，锁定头集没有其间接依赖 linux/limits.h。改用已有的
stdint.h 固定宽度常量。独立 Linux 试验确认旧式非正计数会唤醒一个符合条件的
等待者，未知比较码会先完成有效更新。正式探针覆盖两者。Linux 控制组使用
未修改的 Ubuntu glibc 2.35 与配套头文件和 CRT。本地补充对照用 QEMU 启动
Debian Linux 6.12.117，载入本次单核的探针、loader 与 libc。

首版 `c05aff2b` 在本地两个 CPU 配置均通过原生 12 项、动态 19 项。
[首版 CI](https://github.com/Xiao-John/XylophoneOS/actions/runs/48945567767)
通过原生单核 45、四核 38 项和两份动态 19 项，已比对合并树、原始归档及
Linux 对照。#648 的验收解析修正合入开发分支后，以新执行源重新构建验收。
基线更新至 `19ef1951`，保留首版运行和该次复测的不同构建身份。

## 最终复现

执行源 `39f48ed9997b36bdb48cdb6cbedca68e19e963e6`，本地与 CI 的系统和普通 SDK build
`a2b810c1fff9b36c`。本地 Python 3.12.15、QEMU 11.1.2、GCC 16.2.0、
binutils 2.47.20260726、NASM 3.02。线程 SDK 使用现有锁文件对应的 newlib
4.6.0.20260123 源码包，NEWLIB_ARCHIVE 指向该包。原有缓存缺少构建期成员清单，
从锁定字节重新生成独立前缀。构建、原生与动态客体验证均串行。

```sh
python3 tests/mwh_linux_threads_host.py --sanitize
python3 tests/mwh_context_frames_host.py --sanitize
python3 tests/mwh_dynamic_output_test.py docs/reports/mwh_signal_output_replay/ci_failed.serial.txt
python3 scripts/build.py --output-dir build/mwh_wake_op_v2_system
clang++ -std=c++20 -Wall -Wextra -Werror -Isrc/shared/include tests/mwh_execution_domain_table_test.cpp -o build/mwh_update_table
build/mwh_update_table
for cpus in 1 4; do
    python3 tests/mwh_execution_domain_guest.py --system build/mwh_wake_op_v2_system \
        --output "build/mwh_wake_op_v2_native_$cpus" --cpus "$cpus" \
        --case word_normal --case word_timeout --case word_interrupt_first --case word_wake_first \
        --case word_delay_timeout --case word_delay_interrupt --case word_delay_broker_exit \
        --case normal --case word_multi --case word_update --case word_update_same --case word_update_interrupt
done
for cpus in 1 4; do
    python3 tests/mwh_dynamic_guest.py --system build/mwh_wake_op_v2_system \
        --output "build/mwh_wake_op_v2_dynamic_$cpus" --cpus "$cpus" --signals --async-signals \
        --inputs build/mwh_signal_snapshot_inputs --thread-inputs build/mwh_signal_snapshot_thread_inputs
done
python3 scripts/license_audit.py --build build/mwh_wake_op_v2_system
python3 scripts/build_threading_newlib.py --archive "$NEWLIB_ARCHIVE" --output build/mwh_wake_op_sdk_v2_newlib --jobs 8
python3 scripts/build_threading_sdk.py --newlib-prefix build/mwh_wake_op_sdk_v2_newlib/prefix \
    --output build/mwh_wake_op_sdk_v2_sdk --logs-dir build/mwh_wake_op_sdk_v2_sdk_logs
```

本地核对 2774 项系统输入、原生及动态源码、ISO、普通 SDK 和探针。
主机线程及现场 ASan/UBSan、ABI 文档、执行域表、失败串口回放和五个反例均通过。
按 COMMON_FLAGS 使用 clang++ --target=aarch64-none-elf 编译 8 份公共内核
C++ 文件以及 execution_domain.hpp、thread_lifecycle.hpp 两份头，仅编译。
线程 SDK 按 Git 复核 350 项输入，校验 1362 项产物，
与普通 SDK 比对两份头及 v4 至 v7 的回执描述。独立线程 SDK 客体和 C++ 运行库
未执行。完整许可检查仍停在基线 tests/f25_wait_handshake_model.py 缺少 SPDX。

本地 1、4 CPU 原生各 12/12，动态各 19/19。固定 QEMU 11.1.3 的
[CI](https://github.com/Xiao-John/XylophoneOS/actions/runs/48947006956)
原生单核 45/45、四核 38/38，动态各 19/19。四核先中断的场景，本地 CPU 3 领取
owner CPU 0 的字等待，CI 由 CPU 2 领取 owner CPU 3 的字等待。后续运行现场均
回到 owner。Linux 与 XOS 在各自环境执行同一份探针，先验证只读失败无唤醒，
再验证信号退栈重入等待者可和另一人同时被领取。见[报告](../reports/mwh_futex_wake_op/README.md)。
后续以实际 128 上下文测试拒绝点、重启及回收。PI、任意等待掩码、共享 backing
及同进程并行调度尚未验收。

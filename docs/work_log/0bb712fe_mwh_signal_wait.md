# MWH F13-C10 · 同步领取与限时等待普通信号

开发基线为 #650 的 `8ddf9985`。本阶段维护 Linux 信号等待、共享 siginfo 布局、宿主与真实 glibc 探针、动态回归及契约和报告。限定为单实例普通信号，复用 sys128 op25/26/28 与既有受控 copy，Linux syscall 128 的策略由用户态解释。目标是让线程与进程挂起项恰好领取一次，区分到期、无效输出和其他处理函数介入。

## 收尾提交

已实现普通信号的同步等待、非阻塞轮询和线程、进程挂起项领取。超时先完成时
保留原返回值，后来到达的被屏蔽信号留给下一次等待。处理其他信号时返回 EINTR。
复用现有内核能力，Linux ABI 策略和 128 字节 siginfo 都在用户态。
缺少期限与捕获能力时返回 ENOSYS，实时队列、取消和进程组信号未包括在内。

[预跑回执](../reports/mwh_signal_wait/README.md)区分了初版和提交版探针，
保存各自的真实串口和 Linux 对照。基线 SDK 上构建的候选 MWH 经输入摘要核对，
未将预跑算作提交版的全量组合构建。本地使用 Python 3.12.15、Clang 21.0.0、
GCC 16.2.0、Binutils 2.47.20260726 及 QEMU 11.1.2。

```sh
python3 tests/mwh_linux_threads_host.py --sanitize
python3 tests/abi_doc_consistency.py
python3 tests/mwh_dynamic_output_test.py docs/reports/mwh_signal_output_replay/ci_failed.serial.txt
python3 docs/reports/mwh_pthread_capacity/replay.py
```

以上收尾检查通过。既有全库许可检查仍报基线文件
`tests/f25_wait_handshake_model.py` 缺少 SPDX。

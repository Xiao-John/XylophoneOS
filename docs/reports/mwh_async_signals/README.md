# MWH F13-C3 异步信号验收

本地执行源 `71e87e58a4587f0d9f828f7e2a20def84ae40ad3`。固定 QEMU 11.1.3 的 CI
执行合并树 `003df8e4f6b3e3540818bb229af37a6833daff88`，与实现提交的树一致。
系统和 SDK build 均为 `1fb34047279c6cb2`，各自 ISO、SDK 及输入摘要见对应报告。

| 配置 | 原生套件 | 动态套件 | 空闲页 / 任务 / 完成项 |
|---|---:|---:|---|
| 本地 1 CPU | [2/2](native_1.json) | [12/12](dynamic_1.json) | 129328 / 3 / 1 |
| 本地 4 CPU | [2/2](native_4.json) | [12/12](dynamic_4.json) | 129327 / 3 / 1 |
| CI 1 CPU | [39/39](ci_native_1.json) | [12/12](ci_dynamic_1.json) | 129328 / 3 / 1 |
| CI 4 CPU | [32/32](ci_native_4.json) | [12/12](ci_dynamic_4.json) | 129327 / 3 / 1 |

每套动态用例在两个不同 pthread 上观察到两次 SIGUSR1 递送和两次 `rt_sigreturn`。
处理函数检查 RIP 在无 syscall 的计算循环内，返回后夹具检查 RAX 和 XMM0；另一线程
在夹具记录的地址实际登记 `FUTEX_WAIT_PRIVATE`，随后被中断并观察到 `EINTR`。
同一 CI 夹具 ELF 使用锁定官方 glibc 和 loader 在 Linux 上通过运行、等待和总结果标记。 [Linux 对照](ci_async_linux.txt)

原生用例覆盖中断先领取、重复请求合并、旧接口跳过异步事件和 token 单次消费，
随后重新捕获运行现场。普通 wake 先领取时，运行现场及目标最终读取到的返回值
均为 37。四核 CI 实际观察到 CPU 3 为 owner CPU 0 的目标领取字等待，随后在 owner
CPU 0 捕获运行现场。所有套件逐例恢复各自资源基线。 [四核原始串口](ci_native_4.serial.txt)

宿主 ASan/UBSan 和执行域表检查通过。许可审计失败于基线中的
`tests/f25_wait_handshake_model.py` 缺少 SPDX 标识。 [宿主日志](host.txt) · [许可日志](license.txt)

接口范围、执行命令及后续验收项见专项文件。 [契约](../../contracts/mwh_context_interrupts.md) · [工作记录](../../work_log/192bc5f4_mwh_async_signals.md) · [CI](https://github.com/Xiao-John/XylophoneOS/actions/runs/48793922234)

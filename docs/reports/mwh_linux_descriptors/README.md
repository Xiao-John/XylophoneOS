# MWH F14-A–D 文件描述与就绪等待验收

执行源码 `71c15b8d0bbd12921bc6278e847aaad179a570ca`，系统和 SDK 构建
`d63cf733b7957760`。系统清单中的 2789 个输入与源码逐项核对，ISO 与 SDK
摘要见 [本地身份](provenance.json)。[CI 49121192879](https://github.com/Xiao-John/XylophoneOS/actions/runs/49121192879)
的合并树与执行源码的 Git 树相同，父提交、归档编号与 SHA-256 见
[CI 回执](ci_receipt.json)。报告提交只归档验收材料。

| 执行环境 | 单核 | 四核 |
| --- | --- | --- |
| 本地动态 | [25/25](dynamic_1.json) | [25/25](dynamic_4.json) |
| CI 动态 | [25/25](ci_dynamic_1.json) | [25/25](ci_dynamic_4.json) |
| CI 原生执行域 | [45/45](ci_native_1.json) | [38/38](ci_native_4.json) |

单核和四核的空闲页、任务和完成记录分别为 `129328/3/1` 与
`129327/3/1`。动态每项均恢复到本套基线。原生套件另含未绑定拒绝的独立断言。
CI 四核 83 次远端页操作均在首次成功。每份报告都有同名前缀的原始串口。

## 四个 glibc 消费者

- fd 验证共享文件偏移、独立 FD 标志、dup2/dup3 原子替换、线程别名、映射和 writev。
- eventfd 验证普通及信号量计数器、满值写停驻、FD 复用及信号。
  TID 5 收到 EINTR。TID 6 以 SA_RESTART 返回原指令并第二次停驻，随后完成 8 字节读取。
- poll 验证混合对象、重复条目、无效 FD、可读写、空集合和有集合的超时及 EINTR。
- epoll 验证 LT、ET、ONESHOT、队列变化、FD 复用和两个等待者的竞争。
  竞争时一个取得事件，另一个在原时限重停并在重新启用后取得第二个事件。

本地 Linux 6.12.117 控制使用锁定的 Ubuntu loader、libc 和 true。每个
`linux_*.serial.txt` 记录实际 ELF 摘要、标志及退出状态。退出均为零。
四份 ELF 与本地两套动态客体的相应二进制逐字节一致。CI 的四个 Linux
对照输出见 `ci_*_linux.txt`，各自摘要绑定到 CI 同轮的客体 ELF。
两处工具链生成的 ELF 按各自构建核对。

[宿主回执](host.txt) 覆盖 ABI、3 组打开描述、3 组 eventfd、5 组 epoll、
35 组线程、2378 项信号帧检查和页更新。C++ 宿主测试启用 ASan/UBSan。
[许可证扫描](license.txt) 在既有 `tests/f25_wait_handshake_model.py`
缺少 Apache-2.0 标识处中止。

## 预跑与回放

较早的四核预跑中，shell 的命令回显被完整的调度迁移诊断分割。原版宿主回放
报 `AssertionError: ('fd', 0)`。该次目标正常退出，预跑未绑定提交。
[原始片段](preflight_echo_failure.serial.txt) 从一个提示符保留到下一个，
[片段回执](preflight_echo_failure.json) 记录完整串口摘要和偏移。
修正只在查找命令时识别格式完整的迁移行。四份正式动态串口再次通过
`tests/mwh_descriptor_output_test.py` 回放，破坏标志、调用号、返回值或
等待次序的样本均被拒绝。

范围与复查入口见[描述符契约](../../contracts/mwh_linux_descriptors.md)、
[动态运行器](../../../tests/mwh_dynamic_guest.py) 和
[同轮测试配置](../../../.github/workflows/mwh_f12_runtime.yml)。
本轮只验收单实例、同一进程的文件描述和事件等待子集。

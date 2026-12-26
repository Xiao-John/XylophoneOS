# MWH F14-H 临时信号掩码与精细时限

2026-12-13。受控线程使用无限 op28，代理按最早绝对时限等待现有 op20，
op25/26 竞争后在同一事件上重查并完成。沿用现有 ABI。
主 agent 负责隔离暂存 pwait_stage 的 linux_threads.cpp/.hpp、broker.cpp、
信号与到期、契约、集成和实测。process_lifetime 独占 tests/fixtures/mwh/pwait_probe.c，
signal_semantics 独占 tests/mwh_linux_threads_host.py，vm_coverage 独占
tests/mwh_dynamic_guest.py 及 tests/mwh_descriptor_output_test.py。

统一 ppoll、epoll_pwait 和 epoll_pwait2 的掩码、等待与捕获。检查真实信号帧、到期恢复、就绪和剩余时间回写。

实现边界见[文件描述符契约](../contracts/mwh_linux_descriptors.md)。

实测临时掩码、到期恢复与四次信号递送及返回。执行源码 `74052cae`、系统 `2e94cfdaa8cdbaf3`。
本地单核和四核各 29 项通过。CI 141 项通过。四核首次线程容量失败及复跑见
[联合验收](../reports/mwh_linux_socketpair/README.md)。

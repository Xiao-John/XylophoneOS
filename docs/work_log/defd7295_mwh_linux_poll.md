# MWH F14-C poll 就绪与等待

2026-12-13。沿用 sys128 25/26/28，用户态实现 poll(7) 与有限描述符就绪集。
暂存分工为 process_lifetime 独占 linux_poll.hpp，vm_coverage 独占
poll_probe.c，signal_semantics 独占 mwh_linux_threads_host.py，主 agent
负责线程生命周期、就绪通知与期限、运行器、文档、整合和实测。

保存槽位代次，仅写回 revents。验证复用、超时、重复 FD 与信号打断。

实现边界见[文件描述符契约](../contracts/mwh_linux_descriptors.md)。

poll 探针校验 7 个标志，含两种真实超时、读写唤醒和 SA_RESTART 下的 EINTR。
执行源码 `71c15b8d`。本地单核与四核各 25 项动态测试通过，CI 含两类客体共 133 项通过。
[同轮 Linux 对照、门禁与许可证扫描结果](../reports/mwh_linux_descriptors/README.md)。

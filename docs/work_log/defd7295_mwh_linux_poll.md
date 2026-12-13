# MWH F14-C poll 就绪与等待

2026-12-13。沿用 sys128 25/26/28，用户态实现 poll(7) 与有限描述符就绪集。
暂存分工为 process_lifetime 独占 linux_poll.hpp，vm_coverage 独占
poll_probe.c，signal_semantics 独占 mwh_linux_threads_host.py，主 agent
负责线程生命周期、就绪通知与期限、运行器、文档、整合和实测。

保存槽位代次，仅写回 revents。验证复用、超时、重复 FD 与信号打断。

实现边界见[文件描述符契约](../contracts/mwh_linux_descriptors.md)。

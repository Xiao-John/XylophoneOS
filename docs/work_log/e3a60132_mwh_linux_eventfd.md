# MWH F14-B eventfd 与阻塞 I/O

2026-12-13。复用 sys128 op25/26/28，用户态实现 Linux eventfd/eventfd2、
计数器生命周期、阻塞读写、唤醒、信号打断和重启。process_lifetime 独占
linux_descriptors.hpp 新计数器及引用操作，vm_coverage 独占 eventfd_probe.c，
signal_semantics 独占 mwh_linux_eventfd_host.py，主 agent 负责其余生产代码、
测试门、合同、构建、客体和证据。先在隔离暂存区准备。

signal_semantics 继续独占暂存 tests/mwh_linux_threads_host.py，覆盖阻塞操作与信号交错。

实例持有计数和阻塞引用。普通及信号量读取、溢出等待、关闭复用和信号重启按真实陷入验证。

实现边界见[文件描述符契约](../contracts/mwh_linux_descriptors.md)。

eventfd 探针校验 8 个标志。TID 5 返回 EINTR，TID 6 执行重启并再次停驻，成功读回 19。
执行源码 `71c15b8d`。本地单核与四核各 25 项动态测试通过，CI 含两类客体共 133 项通过。
[同轮 Linux 对照、门禁与许可证扫描结果](../reports/mwh_linux_descriptors/README.md)。

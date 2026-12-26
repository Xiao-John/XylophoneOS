# MWH F14-A 打开文件描述与复制

2026-12-13。主 agent 负责整合、测试运行器和文档。process_lifetime 负责
linux_descriptors.hpp 与 broker.cpp，先在本地隔离目录准备补丁。
复用实例既有只读文件及控制台能力，Linux FD 号、描述、标志和偏移驻留用户态。
vm_coverage 独占暂存 tests/fixtures/mwh/fd_probe.c，signal_semantics
独占暂存 tests/mwh_linux_descriptors_host.py。主 agent 负责最终实测和集成。

建立 256 个槽位与独立描述池，验证共享偏移、独立 FD 标志、替换及关闭。

实现边界见[文件描述符契约](../contracts/mwh_linux_descriptors.md)。

fd 探针校验共享偏移、标志、替换、线程、映射和 writev 共 7 个标志。
执行源码 `71c15b8d`。本地单核与四核各 25 项动态测试通过，CI 含两类客体共 133 项通过。
[同轮 Linux 对照、门禁与许可证扫描结果](../reports/mwh_linux_descriptors/README.md)。

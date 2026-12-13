# MWH F14-D eventfd 的 epoll 订阅和等待

沿用 sys128 25/26/28。process_lifetime 独占暂存 linux_descriptors.hpp、
linux_epoll.hpp，signal_semantics 独占暂存 mwh_linux_epoll_host.py，
vm_coverage 独占暂存 epoll_probe.c。主 agent 负责线程、broker、与 poll 的衔接、
宿主时序和客体运行器、验收构建、报告和提交。
vm_coverage 追加独占暂存 epoll_stage/tests/mwh_descriptor_output_test.py，使用真实客体串口复核并拒绝损坏序列。

按打开文件描述身份登记，覆盖水平与边沿、单次唤醒、相同槽位复用、竞争重停及重新启用。

实现边界见[文件描述符契约](../contracts/mwh_linux_descriptors.md)。

# MWH F14-F 本地流上的描述传递

2026-12-13。借助现有用户态对象表、事件和信号生命周期，在本地流中传递文件及
事件计数器描述。process_lifetime 独占暂存 linux_descriptors.hpp 与 linux_socket.hpp，
signal_semantics 独占暂存 linux_message.hpp 和 mwh_linux_message_host.py，
vm_coverage 独占 rights_probe.c。主 agent 负责统一接口、线程中断与恢复、集成、
运行器及实测。沿用现有 sys128，无新内核条目。

补充。vm_coverage 独占 rights_stage/tests/mwh_dynamic_guest.py，signal_semantics 追加 rights_stage/tests/mwh_linux_threads_host.py 的阻塞引用测试。

传递普通文件与事件计数器引用。控制区截断、额度拒绝、受阻后复用、引用释放和身份读回按批复核。

实现边界见[文件描述符契约](../contracts/mwh_linux_descriptors.md)。

实测跨线程附件交接、共享偏移及 288 次附件引用丢弃。执行源码 `74052cae`、系统 `2e94cfdaa8cdbaf3`。
本地单核和四核各 29 项通过。CI 141 项通过。四核首次线程容量失败及复跑见
[联合验收](../reports/mwh_linux_socketpair/README.md)。

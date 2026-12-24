# MWH F14-G 本地有序分组与附件边界

2026-12-13。沿用用户态描述、事件、捕获和信号路径，无新内核条目。
process_lifetime 独占 packet_stage 的 linux_descriptors.hpp、linux_socket.hpp，
signal_semantics 独占 linux_message.hpp、mwh_linux_seqpacket_host.py，
vm_coverage 独占 seqpacket_probe.c 及 mwh_dynamic_guest.py。主 agent 负责
线程就绪、通知、宿主交错、工具链、集成和实测。

补充。vm_coverage 在原暂存范围与 packet_stage/tests/mwh_descriptor_output_test.py
独占零长读写客体以及回放，signal_semantics 独占 packet_stage/tests/mwh_linux_threads_host.py
补充分组阻塞测试，process_lifetime 只读复核临时掩码就绪设计。

每向 16 个有序记录，整包准入。验证空记录与 EOF、短读丢尾、截断长度、附件生命周期及实际阻塞。

实现边界见[文件描述符契约](../contracts/mwh_linux_descriptors.md)。

实测整包截断、空包与零长度操作的语义。执行源码 `74052cae`、系统 `2e94cfdaa8cdbaf3`。
本地单核和四核各 29 项通过。CI 141 项通过。四核首次线程容量失败及复跑见
[联合验收](../reports/mwh_linux_socketpair/README.md)。

# MWH F14-E 本地流套接字对与半关闭

2026-12-13。Linux 用户态代理复用 sys128 op25/26/28。process_lifetime
独占隔离暂存 linux_descriptors.hpp、linux_socket.hpp，signal_semantics
独占 mwh_linux_socket_host.py，vm_coverage 独占 socket_probe.c。
主 agent 负责整合、等待、信号、就绪、运行器、契约、实测和证据。

追加分工。vm_coverage 独占暂存 socket_stage/tests/mwh_dynamic_guest.py 的套接字检查，signal_semantics 另负责 socket_stage/tests/mwh_linux_threads_host.py 的套接字测试。
补充。signal_semantics 负责 socket_stage 的 linux_poll.hpp、linux_epoll.hpp 及 mwh_linux_epoll_host.py 的套接字就绪覆盖。

每向 2048 字节。验证半关闭、别名生命周期、混合就绪、EOF 与信号竞争及退出清理。

实现边界见[文件描述符契约](../contracts/mwh_linux_descriptors.md)。

实测半关闭、信号打断和 SA_RESTART 后二次停驻。执行源码 `74052cae`、系统 `2e94cfdaa8cdbaf3`。
本地单核和四核各 29 项通过。CI 141 项通过。四核首次线程容量失败及复跑见
[联合验收](../reports/mwh_linux_socketpair/README.md)。

# MWH F14-K 匿名管道与原子写

2026-12-13。F10 启动采样有 39 次 pipe2。复用用户态对象和 op25/26/28。
主 agent 负责线程、信号、读写、阻塞与控制、构建及实测。隔离暂存 pipe_stage
中 process_lifetime 独占 linux_pipe.hpp、linux_descriptors.hpp 和
mwh_linux_pipe_host.py，signal_semantics 独占 linux_poll.hpp、linux_epoll.hpp、
mwh_linux_epoll_host.py 和 mwh_linux_threads_host.py，vm_coverage 独占
pipe_probe.c、mwh_dynamic_guest.py 和 mwh_descriptor_output_test.py。

2026-12-22 收尾。执行源码 `c177071a`，构建 `b9849cce4fa984b3`。
本地与 CI 各完成 159 项。命令、范围、资源回收与许可检查结果见
[联合验收](../reports/mwh_shared_pages/README.md)。

# MWH F14-L 消息传递、共享映射与异步通知联合验收

2026-12-13。沿用 F14-I–K 已分配接口。主 agent 负责构建配方、工作流、
串行验收、报告与整合。mix_stage 下 signal_semantics 独占 ipc_mix_probe.c，
vm_coverage 独占 mwh_dynamic_guest.py 和 mwh_descriptor_output_test.py。
process_lifetime 只读复核共享页、memfd 和管道生存期。

2026-12-22 收尾。执行源码 `c177071a`，构建 `b9849cce4fa984b3`。
本地与 CI 各完成 159 项。命令、范围、资源回收与许可检查结果见
[联合验收](../reports/mwh_shared_pages/README.md)。

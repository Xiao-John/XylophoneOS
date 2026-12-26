# MWH F14-I 受控共享页与保护上限

2026-12-13。在途 #684 后独立实现。核对 main `4a982fe2`、当前分支及在途
MWH 工作后先登记 sys128 31–34，详见[契约](../contracts/mwh_shared_pages.md)。

隔离暂存 shared_stage 内分工如下。process_lifetime 独占 execution_domain.inc、
tasks.cpp、vm_areas.hpp 和新增的架构局部实现。signal_semantics 独占 paging.cpp、
memory.hpp 及 tlb_rendezvous 宿主测试。vm_coverage 独占受控域 guest 运行器、
domain_probe.cpp 与新 shared_pages 客体夹具。主 agent 负责共享头、SDK、
兼容验证、用户态接入、文档、整合与正式构建及验收。

2026-12-14。四核线程容量实测出现 PROT_NONE 私有栈先建 R 再撤读、
op8 两次失效资源不足。先分配 op31 bit9、op7 flags=1/value=0 的
初始 NONE。主 agent 实现该部分并验证旧 flags=0、内容保持和权限拒绝。

2026-12-22 收尾。执行源码 `c177071a`，构建 `b9849cce4fa984b3`。
本地与 CI 各完成 159 项。命令、范围、资源回收与许可检查结果见
[联合验收](../reports/mwh_shared_pages/README.md)。

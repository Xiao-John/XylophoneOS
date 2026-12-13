# MWH 远端 TLB 应答截止点与撤销结果

2026-12-13 基于 #656 的 bbdd4d8f，旧失败见 0cf29e7d。

## 现场追加

普通四核 live_vm 连续两轮在远端解除映射时看到 -3。登记已有
sys128 op9 在撤销失败时区分资源失败和地址缺失，维持旧 ABI。主 agent
负责 TLB mailbox 及 x86_64 的时限边界检查、执行域错误映射与重验。
vm_coverage 独占暂存 tests/tlb_rendezvous_host_test.cpp 的边界回归。

第二轮分工。process_lifetime 独占暂存 tests/mwh_page_update_host.py。主 agent 负责 page_update.hpp、生产消费者、客体和内核诊断。
第三轮分工。process_lifetime 独占 tlb_recovery 中 paging.cpp、tlb_rendezvous_host_test.cpp 的单叶 PT 优化和测试。vm_coverage 独占 tlb_recovery 中 domain_probe.cpp、mwh_execution_domain_guest.py 的现场复核和报告。

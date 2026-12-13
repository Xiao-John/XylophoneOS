# MWH 远端 TLB 应答截止点与撤销结果

2026-12-13 基于 #656 的 bbdd4d8f，旧失败见 0cf29e7d。

## 现场追加

普通四核 live_vm 连续两轮在远端解除映射时看到 -3。登记已有
sys128 op9 在撤销失败时区分资源失败和地址缺失，维持旧 ABI。主 agent
负责 TLB mailbox 及 x86_64 的时限边界检查、执行域错误映射与重验。
vm_coverage 独占暂存 tests/tlb_rendezvous_host_test.cpp 的边界回归。

第二轮分工。process_lifetime 独占暂存 tests/mwh_page_update_host.py。主 agent 负责 page_update.hpp、生产消费者、客体和内核诊断。
第三轮分工。process_lifetime 独占 tlb_recovery 中 paging.cpp、tlb_rendezvous_host_test.cpp 的单叶 PT 优化和测试。vm_coverage 独占 tlb_recovery 中 domain_probe.cpp、mwh_execution_domain_guest.py 的现场复核和报告。

## 收到真实资源失败之后

b8a2085b 的八轮定长四核复验，第二轮和第六轮确认在等待期间缺少目标应答，
相应 op9 返回 -7。第八轮也看到一次等待失败，随后 op9 为 0。叶项已成功移除后
原来的空表剪枝另有独立失效点，单次诊断不能代表这次页面操作失败。
单核五项、四核完整集成 38 项及原提交的 CI 通过。失败和成功都保留原始记录。

83c4dcfd 将最后一项同其独占 PT 一次断开，按原截止点确认并回滚。允许在
成功之后另行剪上层。宿主用同 PD 不同 PT 的锚点确认一次失效，非零隐藏
兄弟项仍保留。首次缺应答的记录延迟至回滚之后打印。

用户态以页为单位处理失败。首次 -7 后只对保护或撤销让出执行、记录结果并
另行发起一次请求。不同操作必须独立通过令牌和期限检查。客体额外验证旧页
及心跳，分列 42、12、13、16 次计划操作的首次通过与恢复通过。宿主同时验证
不应重试的操作和错误。VM 取消回归适配了执行域退出钩子，显式检查进程身份。

## 验收

[原始证据与复验步骤](../reports/mwh_tlb_acknowledgement/README.md)。合并八轮
帧恢复夹具后，53670278 上四核连续 8 轮、严格复验 1 轮、单核 1 轮、四核
完整集成及普通线程/COW 回收均完成。原 8 轮中 663 次页更新首过、1 次明确
恢复通过。旧 2 次失败保留。远端同树 CI 的 125 项通过，单核四核原生各 83 次
页更新均首过。通用代码八个文件 AArch64 编译通过。完整许可检查停在既有
tests/f25_wait_handshake_model.py 的 SPDX 缺失。

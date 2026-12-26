# MWH 活执行上下文的受控 VM 更新

范围：在同进程一个上下文持续运行、另一个上下文陷入 broker 时完成受控单页
建立、权限变更、解除与同址重用。基线 main `0e064361`，复用本线稀疏工作树、
单个外置构建目录，构建/客体串行；用户明确授权子代理并行开发。

主 agent 负责执行域准入、真实 owner 诊断、契约、整合、构建与客体验收；
测试子代理负责 `domain_probe.cpp`、`live_vm.S` 及客体 runner；
TLB 子代理独立审查后负责 `paging.cpp` 与生产页表 host 夹具。
文件范围先登记本线交接，无重叠修改，共享 state 由合并者更新。

## 机制与兼容

按 C20：sys128 原有 page_map/protect/remove 已有认证 broker、delivered token、
目标代次、VMA、pin、权限和预算检查。原 local-only 租约为 owner 本地的不可失败
批量发布保留；它拒绝其他 CPU 驻留，因此不能满足多线程 Linux 的远端 broker
单页更新。复用现有逐项 TLB generation、有限 ACK 和 kernel gate 序列化。
不增加 syscall、结构、flag、feature 或 Linux 专属内核策略。

远端 TLB 替换采用 break-before-make：旧 entry 清零后发出 full-context 失效，
仅在所有目标确认后发布新 entry。失败恢复旧项并保留所有 backing、页表和输出。
因此失败时远端至多持有旧翻译或遇到临时缺页，不会持有新权限/新 backing。
临时缺页通过既有 user_fault 在取得 gate 后重查实际权限并重试，不重复用户操作。

x86-64 无 PCID、无 global 用户映射。硬件不缓存 P=0 项，故真正空 entry 的首次
发布可用 release store；新页表先清零后链接，新 leaf 不经过可能失败的新页暴露。
旧映射移除及页表回收依然必须完成 ACK；超时只恢复/保留，不释放仍可能被引用的页。
具体实现、实际验证、源/产物和失败证据待本轮完成后补记。

## 下一步

在以上实际单页基础上实现用户态 Linux clone/TID/clear_child_tid、futex 与 robust
正常退出，锁定未修改 glibc pthread 的 mutex/cond/join 消费者。完整 MWH 初版仍须
进程/信号、文件/IPC、桌面接入、微信交互与持久化。当前同进程仍按 group 单 CPU
运行，完整同进程 SMP、共享/COW/pager 混合与物理硬件资格分别验收。

## 实际验证与证据

执行源`0d004594`、system/SDK `d9ff7fedf5afd696`。旧准入对照源`66e04bc8`、
build `13d1c675aef4c5e9`，心跳后第一次map实际返回-7；此后fixture修复command9
分派，位于负控失败点之后。失败和最终结果各自保留源码与产物身份。
完整[公开报告](../reports/mwh_live_context_vm/README.md)包含原始串口、工具、源码、
system/SDK/ELF摘要。构建及客体始终串行，源码/scripts/tests/config在验收期间冻结：

```sh
python3 scripts/build.py --output-dir "$MWH_SYSTEM"
python3 tests/mwh_execution_domain_guest.py --system "$MWH_SYSTEM" --output "$MWH_NEGATIVE_4" --cpus 4 --integration --case live_vm
# 完成旧规则对照后，切换最终执行源，重新构建同一专用输出目录。
python3 scripts/build.py --output-dir "$MWH_SYSTEM"
python3 tests/tlb_rendezvous_host.py --output "$MWH_HOST"
python3 tests/tlb_rendezvous_host.py --output "$MWH_HOST_UBSAN" --sanitize
python3 tests/mwh_execution_domain_guest.py --system "$MWH_SYSTEM" --output "$MWH_TARGETED_4" --cpus 4 --integration --case live_vm --case live_vm_read_fault --case live_vm_none_fault --case live_vm_unmap_fault
python3 tests/mwh_execution_domain_guest.py --system "$MWH_SYSTEM" --output "$MWH_STATIC_1" --cpus 1
python3 tests/mwh_execution_domain_guest.py --system "$MWH_SYSTEM" --output "$MWH_STATIC_4" --cpus 4 --integration
python3 tests/mwh_dynamic_guest.py --system "$MWH_SYSTEM" --inputs "$MWH_INPUTS" --output "$MWH_DYNAMIC_1" --cpus 1
python3 tests/mwh_dynamic_guest.py --system "$MWH_SYSTEM" --inputs "$MWH_INPUTS" --output "$MWH_DYNAMIC_4" --cpus 4
```

最终定向4项、完整单核36项、四核integration29项与动态1/4CPU各7项通过。
正常场景42次单页操作及16轮独立页表重建，4CPU均记录真实远端owner；权限撤销
后三种访问产生真实缺页，所有场景精确回收。单核保留三组100轮及35秒等待回归。
普通host与UBSan各9组通过，覆盖8次真实生产页表的ACK边界、失败恢复、旧身份与
mailbox覆盖、退休及嵌套本地租约。首次arm64宿主编译/映射设置失败、最终地址转换
适配与范围见公开README；不将设置失败计为生产内核运行时故障。

本地QEMU11.1.2，固定QEMU11.1.3由PR对应head的CI单独验收。未新增真实客体
CPU不响应、物理失败注入、共享/COW/pager组合与同进程并行SMP资格。远端COW
扩展还需处理临时nonpresent写对最终COW页的重试；当前新增路径没有该消费者。
复用4棵全局登记树中的本线树，新增工作树/容器为0；本线约48MiB、单个系统约102MiB，
两者低于128MiB控制线，旧对照系统manifest另存本地失败证据目录。

## 后续消费者的实际依赖

已核当前launcher仍用单线程bind，broker仍为全局clear_tid且sys60与sys231整组退出；
下一PR须按event.target_tid维护Linux TID/clear_tid/robust/sigmask，sys60单线程退出。
锁定Ubuntu libc在0x945dc使用cloneflags0x3d0f00，pthread_join在0x96530调用
WAIT_BITSET helper；调用闭包需要rt_sigprocmask、24字节robust head及NULL timeout的
WAIT_BITSET/CLOCK_REALTIME/MATCH_ANY。该勘查不构成pthread运行验收。按契约实现
真实信号状态、原子TID发布/退出清零唤醒，再以未修改glibc mutex/cond/join验收。

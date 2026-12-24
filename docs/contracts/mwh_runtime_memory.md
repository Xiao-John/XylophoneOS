# 执行域受控页与线程指针扩展 v1

F12需要让未修改动态解释器在SYSCALL暂停期间建立/保护/释放目标页，并安装自己的TLS。
已有sys17只接受building子任务，普通VM接口只操作调用者；代理不能用现有机制完成。
扩展sys128通用操作，Linux mmap/brk/arch_prctl解释仍由用户态负责。
内核 dispatch 与 SDK 扩展发现已实现；动态 Linux 客体资格仍由固定源码客体记录。

## 兼容和发现

后续 [v8 共享页](mwh_shared_pages.md)独立扩展 op7 的 flags=1、value=0，
以及 op8/9 的目标共享视图。下表描述原生私有页的 flags=0 行为。

保持96字节request、64字节information、128字节event及operation 0..6。
query flags=0返回原profile/features=1；query flags=1显式请求扩展发现，支持时features=3，
其余信息与原字段含义保持。旧内核拒绝flags=1，调用方据失败拒绝启用扩展。
不改变原SDK的available结果，不复用reserved字段。无新syscall号。

新增operations 7 page_map、8 page_protect、9 page_remove、10 thread_pointer。
仅指定broker、当前binding/image generation、已delivered且仍暂停的同一token有效。
controller不能使用这些操作。其余未用字段和RSI/RDX必须零；错误沿用sys128。
退出、撤销、超时立即使操作失效。每次处理至多一页，不在内核解释文件或Linux标志。

| 操作 | 有效字段（除公共头/action） | 语义 |
|---|---|---|
| 7 | binding/token/address/buffer/length/value | address页对齐；length=0..4096，buffer为broker的初始字节（length=0时buffer=0）；其余清零。value为通用protection 1=R、3=RW、5=RX；新页独占、零填未初始化区；已有映射返回state，不替换。成功0。 |
| 8 | binding/token/address/value | 一页保护，value=0/1/3/5；禁止W+X；支持已存在的PROT_NONE页；成功0。 |
| 9 | binding/token/address | 解除一页并归还该进程的物理页和页表/元数据。缺页返回 address，撤销旧翻译的资源失败返回 resources，成功 0。 |
| 10 | binding/token/address | 设置token所属目标线程的FS线程指针（旧单线程profile即主线程）；地址16字节对齐且目标至少16字节驻留可写，成功0；保存值由调度恢复，broker自身FS不变。 |

页操作限定[0x40000000,0x5fe00000)中owner=0的image页；不触及原生heap/TLS/
stack/startup、设备、共享grant或pager。线程指针可位于当前低用户窗口的驻留可写页。
该范围允许ET_DYN选择基址，输入ELF字节不修改。扩大地址范围或映射对象类型需独立契约。
新页计入目标现有进程/祖先页预算和process_max_pages；初始复制最多4KiB计入该页建立，
不消耗已有copy操作的64KiB/token额度，普通copy额度保持。失败不发布半页或扣除页计数。
保护/解除先校验归属、pin、元数据容量及TLB更新资格；SMP复用已有地址空间更新协议，
回收不得早于远程失效确认。broker只在用户态迭代批量事务，并承担Linux层区间/回滚语义。

F13活上下文接入：单页操作复用逐项TLB事务，允许目标同伴继续在远端CPU执行。
清除旧entry、所有驻留CPU确认失效后才发布新entry；应答失败恢复旧项，保留
原物理页、页表和VMA，原有错误域不变。新建页以真正空entry发布；旧页回收先确认
失效。全局gate序列化VMA/预算/页表与退休，远端失效处理不获取该gate。
owner本地copyout/COW与多页不可失败批量租约继续独立准入，不能从本单页资格
推导它们可在任意远端活上下文下运行。无新ABI布局/功能位，旧query结果保持。

页移除曾将底层资源失败折入 address。修正后，失效应答不足时保留旧映射并
返回已有的 resources，与页保护路径相同。所有消费者都须检查结果，旧版本上
仍可能收到 address。应答到期判定及回滚遵循 [SMP 契约](smp_foundation.md)。

MWH 的单页消费者只对 page_protect 或 page_remove 首次返回 resources 的
情况记录原操作，让出执行，再以同一有效令牌提交一次新请求。每次失效独立
获取票号，内核不延长原时限。第二次结果直接返回调用方。page_map、copy、
已成功的页及其他错误均不重放。live_vm 夹具还须在两次请求间复核同伴心跳
和旧页首字，原权限为 NONE 时验证读拒绝。运行器逐案分列首次通过与恢复通过，
`--strict-page-updates` 可要求所有更新首次成功。

实现：operation 7–10 已接入 `execution_domain.inc`。扩展查询仅在 flags=1 时报告 features=3，
flags=0 与旧 `available()` 仍严格要求 features=1。映射使用目标 image VMA owner=0、进程及祖先预算，
通过现有 VM 安装/保护/移除和 TLB rendezvous；FS base 使用线程现有 `thread_pointer` 字段，
由 `switch_to` 在目标恢复时加载，broker 的 FS 状态不变。

验收新增 `tests/fixtures/mwh/pages_tls.S`：broker 建立并初始化 TCB 页，测试 R/RX/RW 保护转换，设置目标 FS base，目标通过 FS:0 校验后再次陷入并移除该页。`tests/mwh_execution_domain_guest.py` 将此客体纳入完整与 SMP integration 流程。

验收：旧query不变、扩展发现、外域/旧token拒绝、重复map、零填、页额度失败、W^X，
protect-none/read-write/read-execute、remove后复用、目标TLS和broker TLS隔离、退出回收，
单核与四核组合；再以未修改Linux ld-linux/libc和两个独立动态程序验证消费者。
#613 的固定工具链单核完整组与四核 integration 已通过，真实动态 Linux 消费者由
#628 的 [profile](mwh_dynamic_profile.md) 逐项限定：未修改 Ubuntu ld-linux/libc 的
true/echo、自有动态 VM 探针及拒绝/回收已在1/4 CPU通过；完整文件/VM语义继续验收。
回滚需停止使用扩展的实例，再替换匹配内核/SDK；旧静态profile可继续独立验证。

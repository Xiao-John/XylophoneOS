# F13-A：受控执行域多上下文契约

状态：implemented / 受控上下文切片，实际资格见
[实现与回执](../work_log/0de835ab_mwh_execution_contexts.md)。属于F13线程与进程模块
的第一片，扩充通用执行机制。Linux clone/futex/robust list/信号策略仍在用户态；
动态消费者的Linux线程接入与限定资格见[线程profile](mwh_linux_threads.md)。

## 必要性与已有机制

现有原生sys38–52由本进程运行库创建线程，分配自己的stack/TLS arena；不能由经过
认证的外部broker为目标构造Linux保存现场。F11每binding仅一个陷入槽且恢复主线程，
无法承载同时阻塞和运行的多个目标线程。由用户态轮询、在同一线程切换Linux TID，
或把Linux syscall/clone标志移入内核，均不能满足1:1线程及独立等待语义。

本扩展复用真实thread_record、FPU状态、资源预算、owner-CPU调度与TLB协议。内核
只解释明确的通用执行上下文、身份、内存权限和生命周期，不解释Linux syscall号、
clone标志、pthread TCB、futex或Linux信号。保留原生线程profile和旧资格的边界。

## ABI认领与旧行为

认领sys128 operations **11–15**：

| op | 名称 | 主体/输入 | 结果 |
|---|---|---|---|
| 11 | query_contexts | 普通原生调用者；request只有action非零，RSI指向96字节information_contexts | 成功0，输出v2；旧内核拒绝，不启用 |
| 12 | context_prepare | 指定broker；binding、已delivery的源token、buffer指向40字节context_seed、length=40 | 正值新TID，尚未发布；失败保持源token及目标不变 |
| 13 | context_start | 指定broker；binding、源token、value为该token创建的reserved TID | 成功0，仅发布该上下文 |
| 14 | context_abort | 同上 | 成功0，释放未发布上下文；不消费源token |
| 15 | context_finish | 指定broker；binding、目标token、value为符号扩展i32终态 | 只结束该token所属上下文；最后上下文结束时发布进程终态 |

原96字节request与128字节event尺寸/字段保持；新操作未用字段必须零。
information_contexts是独立96字节输出：沿用information的64字节前缀布局，头部
version=2、size=96、profile=1、features含bit2(4)；offset64/68为u32全局/每目标
上下文容量，offset72/76为u32每上下文请求槽数(1)/context_seed字节数(40)，
offset80/88为两个保留u64且零。不得把旧information的reserved改作新字段。

旧query flags=0返回features=1，flags=1返回features=3，均保持原有尺寸和严格包装器。
新消费者只经op11发现扩展。成功查询不等于目标已获多线程授权。

bind新增显式flags=1，length为包括主线程及reserved上下文的额度1..128；其他新字段零。
flags=0必须length=0，继续原单线程行为。绑定时预留主线程请求槽并冻结额度，控制者、
broker仍为单线程，保留已有关联/构造权限检查。旧内核不支持该扩展时明确拒绝flags=1。

context_seed的40字节布局：u32 version=1/size=40，u64 reserved=0，u64 stack、
thread_pointer、return_value。新上下文从源token保存的全部通用寄存器、RIP、允许
RFLAGS与FPU快照复制；仅RSP、FS和RAX采用seed显式值。目标内核栈由内核分配，
不接受用户地址；FS仅用于用户态。入口RX、栈RW/对齐和FS驻留RW/16对齐必须验证。
新上下文与源处于同一地址空间、绑定和镜像代次，不能借seed跳到原生入口。

## 请求与资源状态

每个已准入上下文有独立预留请求槽：running → trapped → delivered → resumed/finished。
receive在多上下文profile选择最早未delivery请求；没有新请求返回again。已delivery
请求允许保持等待，其间receive、其他线程和其他实例继续前进。不能以第二次陷入
覆盖第一个token，不能把状态放在binding共用的单个trapped/token字段。

全局槽数受真实线程容量约束，逐上下文准入时一并预留，不能等到陷入才分配。每线程
64KiB copy额度、单调绝对deadline及单次完成分别计数。token全局不复用，绑定、TID、
镜像代次和wait generation必须一并匹配；过期/重复/外域操作保持原stale/denied。

prepare原子预留线程槽、TID、内核栈/FPU记录、请求槽及进程树额度；任一步失败全部
回滚，不发布TID或改变源返回值。start后abort拒绝；源token完成前未start的reservation
自动abort。源token失效、超时、broker/controller退出或整进程退出撤回reservation。
已start子上下文寿命归属执行域，可独立退出；整组终止先停所有CPU、取消所有wait与
请求，再回收共享地址空间，不能先释放任一仍运行线程的页。

借用Linux已映射栈/TLS，仅拥有线程执行资源；线程退出不自动释放这些用户页，
由broker按Linux生命周期处理。当前低地址image映射可用于小型探针；大地址布局、
保留/commit/驻留和内存容量属于F22/受控VM后续扩展，不能推导128个完整Linux栈可用。
context_finish最后线程发布其i32终态；Linux组退出/主线程终态选择由broker统一裁定，
必要时使用原complete_exit结束整个进程。原complete_exit继续表示整个目标退出。

## SMP、内存与失败

complete、thread_pointer和copy在多上下文profile按token定位具体thread_record；
FS修改只影响该上下文。调度恢复仍经owner CPU发布，保留线程FPU/FS及wait generation。
进程生命周期锁、VM更新rendezvous和copyout准备遵循既有锁序；不持锁等待服务消息。
peer仍可写应用内存，broker必须复制元数据后解析，不能声称多次copy构成一致快照。
地址/页权限每次重新核对；跨CPU解除、故障、退出后旧token不能访问复用对象。

仍使用execution_domain::result；shape/address/denied/stale/state/resources分别返回。
错误不伪装创建成功，不消费可重试事件，不把恢复失败转为成功。VM更新不能取得安全
更新资格时返回真实失败。超时或broker故障沿已有整域终止策略，保留诊断和回收证据。

## 验收拆分

1. Host：布局/旧形状、每线程独立slot、额度/耗尽/回滚、token/代次、退出单次领取。
2. 单核guest：2个实际Linux调用上下文、TLS/FPU/栈隔离，一线程保持未完成陷入时另
   一线程继续；非主线程恢复、退出不杀同伴、主线程先退出与最后线程终态。
3. 生命周期：prepare/start/abort每个失败点、源token完成/超时、重复start、外域操作、
   controller/broker死亡、整域kill、连续100轮清理；无唯一源码/日志仅存临时目录。
4. 4CPU：至少两个CPU实际执行，跨核恢复与活线程VM更新、终止竞争，精确资源回收。
5. Linux消费者：先自有clone/TLS小程序；然后单独F13-B交付原子compare-and-park/wake、
   clear_child_tid/robust退出与未修改glibc pthread。futex/信号/exec不由F13-A通过推导。

当前调度器以整个process group为单位选择一个CPU。线程是1:1真实内核上下文，
同进程抢占及迁移已经存在；4CPU验收覆盖独立broker/target的跨核执行和恢复，
同一进程的多个线程同时在不同CPU执行仍属F24后续工作。验收项4中的VM/终止
竞争也须按实际案例记录，不能从online=4推导所有并发场景通过。

F13-B futex等待及F13-C fork/exec/wait/信号的具体ABI另行认领。PI/shared futex、
异步信号打断纯计算线程、signal frame/sigreturn校验和zygote须有各自真实客体。

## 回滚与交付

认领已通过#629合入；#631同步共享头、SDK、实现及客体，op11发布feature bit2。
回滚先停多上下文实例，再换匹配SDK/内核；旧单线程F11/F12继续独立回归。
本契约不改变原生GNU线程资格，不承诺微信已能启动。

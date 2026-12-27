# MWH Linux 线程消费者 profile

状态：implemented / passed_subset。基线 main `ecea4775`，依赖 sys128
op11–20，公共内核 ABI、原生 GNU pthread profile 和 wire 布局沿用既有契约。
Linux 号码、clone 标志、虚拟 TID、futex、robust list 和信号掩码由用户态
`src/user/mwh/linux_threads.cpp` 解释。

## 创建与身份

launcher 显式查询等待扩展并选择多上下文 bind，执行域额度包括主线程，最多 128。
普通 `exec-driver` 还受[应用树累计预算](process_tree_budget.md)约束。默认
128 个线程名额中，launcher 和 broker 各占一个。仅有这三个进程时，目标最多
容纳主线程和 125 个工作线程。页数和系统余量可能使创建更早失败。clone
返回 EAGAIN 时 broker 通过 sys87 查询自身所属树的进程数、线程数与上限，
观测失败仍保留原始错误。失败创建不消耗 Linux 虚拟 TID。
每个真实内核上下文对应一个不复用的 Linux 虚拟 TID。初始主线程和进程 PID 为 1，
工作线程与[直接子进程](mwh_linux_processes.md)共用从 2 开始的号码。
getpid、gettid、set_tid_address 与 prlimit64 使用同一虚拟身份。
此身份限本实例，未开放跨实例进程操作。

线程形式的 clone 必须包含 VM/FS/FILES/SIGHAND/THREAD，可附 SYSVSEM、SETTLS、
PARENT_SETTID、CHILD_SETTID、CHILD_CLEARTID。进程形式由 F13-D2 单独解释，clone3
返回 ENOSYS 供 glibc 正常回退。先准备未发布上下文，再以通用原子字操作写入
parent/child TID，最后 start。失败以 CAS 恢复仍属本次发布的值并 abort；回滚
失败结束实例。线程栈与 TLS 由 Linux 运行库拥有，退出不擅自释放 glibc 缓存页。

sys_exit 对本线程执行普通 robust 清理、原子清零 clear_child_tid、唤醒至多一名
shared-key 等待者，再 context_finish。主线程先退出仍允许同伴运行；exit_group
沿既有 complete_exit 终止整个实例。用户地址错误不阻止线程退出。信号掩码逐线程
继承并独立修改，SIGKILL/SIGSTOP 不可屏蔽；sigaction 保存/查询真实进程状态。
普通信号发送、异步捕获、等待中断、SA_RESTART、备用信号栈与 rt_sigreturn 见
[Linux 信号帧](mwh_linux_signal_frames.md)。线程取消继续后续模块。
无地址的休眠及其与异步信号的关系见[期限等待](mwh_context_deadlines.md)。

## 等待和退出

支持 FUTEX_WAIT/WAKE、WAIT_BITSET 的 MATCH_ANY 子集。WAKE_BITSET 的非零
掩码与本档所有等待者相交，零掩码返回 EINVAL。WAIT 为相对单调期限；
WAIT_BITSET 为绝对期限，可指定 MONOTONIC 或 REALTIME。后者按有界的墙钟/单调
采样转换；不承诺等待期间墙钟重新校准后的动态跟随。成功 compare-and-park 消费
token 并阻塞真实线程；不匹配、坏地址、期限、unsupported 分别映射 Linux errno。
PI、requeue、任意等待 bitset 和跨进程共享 backing 均未开放。

当前通用内核队列按 binding/VA/映射身份区分，尚无 Linux PRIVATE key 字段。
本消费者每地址允许一种活动等待命名空间；相反命名空间的 wake 返回0，新增混合
WAIT 返回 EOPNOTSUPP，确保不会误唤醒另一类队列。记录保守保留至对应线程下次
陷入，因此已唤醒而尚未再次陷入的线程仍可触发此明确拒绝。普通 glibc 私有锁和
shared-key clear_child_tid 使用不同地址，各自可阻塞。扩展为完整双命名空间队列
须另行冻结通用机制及真实混合等待资格。

### 条件更新与双队列唤醒

F13-C8 使用[受控字更新](mwh_word_updates.md)实现 FUTEX_WAKE_OP。broker
解释 SET、ADD、OR、ANDN、XOR 和移位标志。两个立即数按 12 位符号扩展，
移位量取低五位，结果按 32 位回绕。对旧值进行有符号 EQ、NE、LT、GE、
LE、GT 比较。两处队列各自检查 PRIVATE 命名空间，第二处始终执行合法的
原子更新，只有条件成立时才允许领取第二队列。若目标线程改写了值，重新
读取并计算替换值和比较结果。连续 32 次不匹配返回 EAGAIN。

旧式 Linux futex 调用在领取第一人之后才检查有符号唤醒计数，因此非正数
等效于上限 1。通用接口的零上限用于跳过条件不成立或命名空间不符的队列。
未知操作返回 ENOSYS。未知比较码在合法更新完成后返回 ENOSYS，两个队列
均不唤醒。参考 [Linux v6.12 等待与唤醒](https://github.com/torvalds/linux/blob/v6.12/kernel/futex/waitwake.c#L148-L317)
与 [FUTEX_WAKE_OP](https://man7.org/linux/man-pages/man2/FUTEX_WAKE_OP.2const.html)。
两地址均需满足受控字映射权限。跨进程共享、PI 及 requeue 仍待独立机制。

### 退出清理

set_robust_list 接受 Linux24字节头；退出有界遍历最多2048成员，每个原子 owner
转换最多32次CAS。只为匹配退出 TID 的普通非PI锁设置 OWNER_DIED、保留 WAITERS
并按需唤醒；list_op_pending 覆盖已清 owner、尚未 wake 的解锁窗口。非法/变化
链表按 Linux best-effort 退出清理，PI标记不处理；不执行无限遍历。超出每 token
copy 预算的列表读取停止，此预算也是当前清理范围。任意故障/外部 kill 的 Linux
robust 语义、PI及共享进程锁继续后续验收。

## 输入与验收

动态 libc/ld-linux 沿用 `dynamic_inputs.json` 的 Ubuntu2.35原字节；新增
`thread_inputs.json` 固定同版本官方头/CRT和少量 Linux errno 头。配方只下载
校验过的归档并选择普通文件；仓库保留来源锁和包原版权文本，不提交下载 ELF。
自有 pthread 消费者分别由真实 Linux 对照和 XOS MWH 运行，解释器/libc 均不修改。

`mwh_linux_threads_host.py` 直接包含生产消费者，以模拟后端核对命名空间及 robust
pending/owner-death 边界。真实 guest 的 raw clone 检查 TLS、创建拒绝、TID发布、
清零/实际等待、虚拟 PID 和独立退出；pthread 检查实际 mutex/condition 对象地址
内成功 park、join 地址与 clear_tid 交集、超时、信号掩码、TLS/返回值和普通 robust
owner death。单核/四核各自绑定实际源码/系统/SDK/输入/串口，逐案例核对资源回收。
启用 `--thread-capacity` 时，另核对 125 个带 64 KiB 栈、4 KiB 保护区的
真实 glibc 工作线程在两地址等待，树预算用满时额外创建被拒。三个不同
TID 收到 SIGUSR1 后按 SA_RESTART 再次等待，一次 FUTEX_WAKE_OP 领取
全部工作线程。逐一 join 后新线程应使用下一个 TID。四核仍遵循 group
单 CPU 调度。同进程并行、128 个目标线程和微信整树容量另行验收。

具体构建结果与未运行项见[工作记录](../work_log/7d31b6a2_mwh_linux_threads.md)。

# MWH Linux 进程、posix_spawn、execve 与 wait4

F13-D2 给 x86-64 Linux 动态程序提供单线程主进程的 fork、glibc fork 和 wait4。
每次启动对应一个 PID 命名空间。它依赖 [F13-D1 受控进程](mwh_controlled_processes.md)
的 v9 回执、[现场恢复](mwh_context_frames.md)、[异步捕获](mwh_context_interrupts.md)
和[期限等待](mwh_context_deadlines.md)。Linux 号码、映射账本、继承策略和状态字
由用户态 broker 处理。沿用 sys128 的请求与权限边界。

## 创建与身份

| 调用 | 当前约定 |
| --- | --- |
| fork (57) | 从已交付的系统调用创建一个私有快照。父进程取得正 Linux PID，子进程取得 0 |
| clone (56) 进程形式 | 退出信号 SIGCHLD，栈参数为零，允许 CHILD_SETTID 和 CHILD_CLEARTID。Ubuntu glibc 2.35 的 fork 使用 0x1200011 |
| clone (56) 启动助手 | 精确接受 0x4111 和独立子栈，供 glibc posix_spawn 使用。要求 [F13-D4 页视图](mwh_controlled_process_views.md) 的 v11 回执 |
| clone (56) 线程形式 | 见[线程契约](mwh_linux_threads.md)。存在未回收子进程时暂停创建工作线程 |
| execve (59) | 初始进程或直接子进程的唯一存活主线程，使用私有根内绝对路径、argv 和 envp。要求 [F13-D3 映像替换](mwh_controlled_images.md) 的 v10 回执 |
| getpid、gettid、getppid | 初始 PID 和主 TID 均为 1，父 PID 为 0。每个直接子进程的主 TID 等于自身 PID，父 PID 为 1 |
| wait4 (61) | 精确正 PID 或 −1，允许 WNOHANG 和空状态指针，rusage 须为空 |

单实例最多三个直接子进程，已退出未领取的子进程仍占槽。根进程的工作线程和
子进程共用单调、不复用的号码，超过 0x3fffffff 返回 EAGAIN。成功回收后可
复用槽位。原生目标、绑定和线程号只用于执行域与诊断，应用得到 Linux 身份。
prlimit64 查询限当前进程。kill、tkill 与 tgkill 限当前进程及自身线程。
本地 socketpair 的 SO_PEERCRED 在创建时确定。子进程继承的端点返回父进程
凭据，子进程自行创建的端点返回子进程凭据。

仅根进程的唯一存活主线程在处理函数之外可创建子进程。要求 SIGCHLD 默认处置、
未设置 SA_NOCLDWAIT。fork 还要求 SIGCHLD 未屏蔽。存在子进程时拒绝把
SIGCHLD 设为非默认、开启 SA_NOCLDWAIT 或新屏蔽 SIGCHLD。子进程有自己的信号动作、掩码和
备用信号栈，初始值从父调用线程继承。待处理队列、投递目标、活动帧与 robust
头从空状态开始。子进程通过自己的首个系统调用绑定原生 TID。

## 控制和资源

launcher 建立两条私有管道，启动确认后等待 broker 请求或 EOF。fork 时 broker 请求
一个空白目标，launcher 以零 stdio 和原应用树预算创建，再以 flags=2 绑定至原
broker。返回的原生 PID 和绑定只在这条私有通道传递。broker 确认、分批复制，
目标由内核发布。确认前不装入用户指定的入口、页或句柄。Linux stdin 及其
别名不能读取这条通道。

CHILD_SETTID 必须在子进程首条指令前可见。broker 先检查单线程、私有映射及
可继承的资源，再在已停止的父线程中用 op19 暂存新 TID。复制期间仅继续同一
op36，结束后以比较交换恢复父字。失败时撤销预留、关闭临时别名并归还账本。
父字恢复失败终止实例。子进程以 CHILD_CLEARTID 的地址开始，set_tid_address
可重设。单上下文 sys_exit 完成普通 robust 和 clear_tid 清理后使用 complete_exit。

私有页由内核逐批复制。broker 对每个子进程独立保存 mmap 游标、brk 和保护信息。
每个子账本保留 2 MiB 虚拟容量，按实际条目数逐页提交。解除映射、改变保护和
扩大子账本均独立于父进程。映射、文件和线程仍受上层应用树与系统实际资源限制。

[文件描述符](mwh_linux_descriptors.md)按进程复制 256 个槽，整个实例共用 256 个
打开文件描述。可继承控制台、普通文件、管道、eventfd 和 AF_UNIX socketpair
的 SOCK_STREAM、SOCK_SEQPACKET 端点。每个别名分别增加引用，独立保留 FD_CLOEXEC。
共享项包括文件位置、O_NONBLOCK、管道队列、eventfd 计数、套接字双向队列、
半关闭状态及排队的 SCM_RIGHTS。一个进程的 I/O 或退出释放最后引用时，
broker 在各进程自己的描述符表中复查就绪条件，以 op25 捕获已停驻的等待。
处理完成再释放独立的阻塞引用。

## posix_spawn

锁定的 Ubuntu glibc 2.35 先尝试 clone3 (435)，收到 ENOSYS 后使用 clone (56)
和 CLONE_VM | CLONE_VFORK | SIGCHLD。启动助手要求当前无未回收子进程，子栈
顶在用户范围内并按 16 字节对齐。调用方可在创建期间临时屏蔽信号，恢复先前
已含 SIGCHLD 的掩码时允许保留该位。未发现 v11 返回 ENOSYS，栈顶为空、
未对齐或超出范围返回 EINVAL，栈顶下方不可写返回 EFAULT。

这里的错误码指 clone 系统调用的结果。锁定的 glibc 在创建前失败时由
`__clone` 把正错误码存入 errno 并返回 −1，posix_spawn 对该返回值取负，
因此库函数实际返回 1。该现象与创建成功后由子助手写回文件或换图错误的
路径分开核对。

broker 按 fork 的描述符与资源规则准备独立子进程。op41 让两进程各自的页表
引用同一组现驻页。子进程从指定栈收到零返回值。父线程停在原 token 上，
代理在处理任何子事件之前先用 op28 令父线程无限期停驻。子进程的 op39
成功提交，或子绑定退休且本地资源清理完成，才由 op25 捕获父线程。只在取得
该线程的新期限等待事件后返回正 Linux PID。父进程仍须用 wait4 领取状态。
若执行前的文件动作或 execve 失败，glibc 助手把 errno 写入父可见的内存，
退出 127，随后父 glibc 领取这个子结果并返回错误。换图成功的目标自行退出
127 时，posix_spawn 返回成功，程序通过 wait4 观察到 127。

助手换图前允许 close、dup2、fcntl、openat、rt_sigaction、rt_sigprocmask、
getpid、getppid、gettid、prlimit64、execve、exit 和 exit_group，均沿用原
参数范围。其余系统调用返回 EOPNOTSUPP，包括 mmap、mprotect、munmap 和
嵌套 fork。文件动作使用独立的槽表，close 不改父表，dup2 的同号动作由
glibc 通过 fcntl 清除 FD_CLOEXEC，共享的打开文件描述仍在父子间传递偏移、
计数和队列。换图后的程序恢复常规 Linux 代理路径。该范围只覆盖受限启动
助手所需的共享现驻页，后续不提供一般 CLONE_VM 线程组的共同映射操作。

## execve

这条路径只在 v10 整份回执通过验证后开启。broker 保持已交付的系统调用，
在原 token 的复制配额和期限内读取路径与两个指针向量。路径须为私有根内的
绝对名称。路径字符串最多 255 字节，拼上私有根并规范化后也须能放入 Files
的 256 字节名称字段。拒绝任何 `..` 分量。argv 和 envp 各至多 24 项，
每项含终止 NUL 至多 4,096 字节，路径及两个向量中的字符串含各自的 NUL
合计至多 16,384 字节。空参数向量补一个空 argv[0]，空环境保留为空。
参数按原字节及原顺序传入，不解析引号或展开变量。

broker 向 launcher 发送动作 2 和只含计数的 16 字节头，再按 4,096 字节
上限分块发送字符串。launcher 复查计数、分隔、长度及完整消费，以零标准流
创建临时构造目标，分别固定主程序和解释器的 Files 读句柄。沿用动态首启的
x86-64 ET_DYN 解析、地址和页面权限规则，两个 ELF 的映射不能交叉。
新栈使用调用方传入的 argv、envp 和新的随机字节，AT_EXECFN 取执行路径，
可与 argv[0] 不同。只有初次启动默认设置 LC_ALL 及按选项设置 DISPLAY。
launcher 以 flags=4 冻结临时目标并回传绑定、布局与受检入口。

broker 确认绑定、核对全部区间和权限并预留足够的映射账本，最后通过 op39
原子换图。成功后核对下一次陷入的原生 PID、TID 及递增的映像代次。
Linux PID、TID、父子关系、待领取结果和未关闭的打开文件描述留在当前进程。
丢弃旧映射、恢复初始 mmap 及 brk 游标，解除旧 memfd 视图计数。只关闭本
进程带 FD_CLOEXEC 的槽位，按最后引用清理 epoll 订阅并复查同实例等待者。
保留屏蔽字、待处理信号和显式 SIG_IGN，其余动作恢复默认。清除旧信号栈、
处理现场、robust 链、clear_tid 与 TLS 状态。拒绝从活动信号处理函数或
仍存活多个线程的进程发起替换，其他进程的存在不影响本次替换。

接口缺失返回 ENOSYS，线程范围或相对路径不支持返回 EOPNOTSUPP。坏指针、
过长路径、超限向量分别返回 EFAULT、ENAMETOOLONG、E2BIG。空路径或文件缺失
返回 ENOENT，越界路径返回 EACCES，格式无效的主程序或解释器分别返回
ENOEXEC 或 ELIBBAD。已知未提交时中止或撤销临时目标，原程序保留文件、
内存与信号状态，可重试。私有通道故障、确认状态不明或换图后账本损坏终止
该实例。沿用 30 秒单次请求期限，避免重放已提交的换图。

## 等待与回收

broker 每轮为各活动绑定各服务一次。多个绑定均无工作时使用 op20 阻塞等待，
按最近的程序期限和 1 ms 上限复查其他绑定。单进程沿用原生等待与显示采样期限。

wait4 先检查已缓存的 Linux 状态，再以父系统调用 token 和精确原生子 PID 调用
op37。无匹配子进程返回 ECHILD，仍在运行且指定 WNOHANG 时返回 0 并保留输出。
需要阻塞时以 op28 无限停驻父线程，释放当前 token 及其 30 秒看门狗。匹配子进程
退休后，broker 捕获父线程、核对原调用号和 TID，用 op22/op23 将 RIP 回退至
原两字节 SYSCALL。只有重新陷入取得的系统调用 token 才可进行 op37。

原生完成记录和子 CPU 统计只领取一次。broker 缓存 Linux 状态字直到成功写回，
故错误用户地址返回 EFAULT 后仍可用正确地址或空指针领取。正常退出取低八位
左移八位。信号终止单独记录信号号，区分正常退出 139 与 SIGSEGV。原生 killed
映射 SIGKILL。故障向量 0、16、19 映射 SIGFPE，1、3 映射 SIGTRAP，6 映射
SIGILL，17 映射 SIGBUS，其余映射 SIGSEGV。当前处理终止状态，不向程序合成
可恢复的同步异常帧。初始 PID 退出时由 broker 撤销本实例尚存的子绑定，
归还各进程等待、描述符及映射账本。

## 拒绝与后续

未发现所需版本时 fork 返回 ENOSYS。子槽或原生进程预算耗尽返回 EAGAIN，
账本分配失败返回 ENOMEM。非空 rusage、按进程组等待、嵌套 fork、并存工作线程、
不支持的 SIGCHLD 策略和继承显示套接字、epoll、memfd 或共享页返回 EOPNOTSUPP。
套接字附件中仍持有 memfd 的情形也在预检中拒绝。跨进程传递范围和解除共享
后的行为见[附件契约](mwh_linux_descriptors.md#消息身份与-scm_rights)。
不支持的 wait 标志、私有快照 clone 的非空栈或额外标志返回 EINVAL。
多线程 execve、共享映射跨进程继承、多线程 fork、完整 SIGCHLD 投递和进程组
仍需独立设计与客体验收。

重放入口见[进程工作记录](../work_log/95a3c54b_mwh_linux_processes.md)和
[套接字继承对照](../work_log/77391719_mwh_fork_unix_sockets.md)及
[换图对照](../work_log/0395c896_mwh_linux_execve.md)。回滚时先结束
活动实例，再一起更换 launcher 和 broker，内核与 SDK 版本按受控进程契约配套。

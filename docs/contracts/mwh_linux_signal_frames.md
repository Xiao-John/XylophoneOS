# MWH Linux x86-64 信号帧

F13-C2 在用户态 broker 使用 [F13-C1](mwh_context_frames.md) 的现场接口。
启动时查询 op21，旧内核上的线程消费者继续工作，新信号发送、pending 查询和
rt_sigreturn 返回 ENOSYS。Linux 信号号、队列和帧布局留在用户态。

## 发送与递送

- kill 只接收当前进程的正 PID，tkill 和 tgkill 只接收该进程的活虚拟线程。
  信号 0 检查身份，未知 PID/TID 返回 ESRCH。进程组、作业控制和实时信号
  使用明确的 EOPNOTSUPP。普通信号 1–31 可挂起，SIGSTOP 不在此档。
- 普通信号分别在每线程队列与进程共享队列中合并。受控线程回到可恢复的
  系统调用边界时，先领取本线程的可递送项，再领取共享项，各按信号号选择。
  rt_sigpending 返回被当前线程屏蔽的待处理集合。新线程继承屏蔽字，
  由空队列和空活跃帧栈启动。线程结束后弃置其私有队列和活跃帧。
- 支持 SIG_IGN、默认忽略和默认终止。终止用现有退出接口记录 `128 + signo`，
  原因另记 broker 诊断。处理函数要求 SA_RESTORER 与用户 restorer 地址。
  递送设置 handler 参数和掩码，支持 SA_SIGINFO、sa_mask、自屏蔽、
  SA_NODEFER 和 SA_RESETHAND。每线程可同时保留八层帧，更深的处理函数
  递送待退栈后再试。此档要求处理函数经 rt_sigreturn 成对退栈，siglongjmp
  等非局部退出会保留原栈槽直到线程结束。
- 已可递送的信号可在进入字等待前阻止入睡。参数、值和期限按普通等待检查。
  支持 [F13-C3](mwh_context_interrupts.md) 时，broker 可请求已知且未屏蔽的
  目标线程在调度点递送，或者领取已登记字等待。普通唤醒先胜出时保留其返回值。
- 支持 [F13-C6 期限等待](mwh_context_deadlines.md) 时，可中断已经登记的
  nanosleep 与 clock_nanosleep。两者即使设置 SA_RESTART 也在处理函数后返回
  EINTR。相对休眠在进入信号帧前按需写回剩余时间，写入失败返回 EFAULT。

## 同步领取普通信号

F13-C10 使用 Linux x86-64 rt_sigtimedwait (128) 支持 glibc sigwait、
sigwaitinfo 和 sigtimedwait。内核仍通过 sys128 op28 记录绝对单调期限和
到期返回值，通过 op25/26 领取被中断的等待。仅当 broker 查询到这三项能力
时启用。Linux 号码、集合、队列、返回值和信号信息由 broker 处理。

- 集合长度为 8 字节，忽略 SIGKILL 和 SIGSTOP，含实时信号的集合返回
  EOPNOTSUPP。复制集合与可选相对 timespec 并校验后，先查本线程，再查
  进程共享挂起项。已屏蔽的目标信号可以被同步领取。只清除选定队列的一位。
  非空输出地址在领取之后写入同一份 128 字节 siginfo 布局，失败返回
  EFAULT，已消费的信号不会重新挂起。
- 无匹配项时，零期限轮询返回 EAGAIN，空指针表示无限等待。非零相对时间
  在首次等待时转换为单调截止点。等待兴趣与实际屏蔽字分别保存，定向发送
  只请求对应线程，进程信号最多选择一个唤醒目标。其他线程可先同步领取
  该共享项，取消旧目标记录。捕获到期后正在运行的旧等待者须保留其返回值与
  原输出缓冲区。消费目标信号不会进入其处理函数。
- 判断 SIG_IGN 等忽略动作时，kill(getpid(), sig) 先查虚拟主线程的实际屏蔽字，
  主线程阻塞该信号时仍可同步领取。主线程已退出时，当前实现仅在存活线程
  全部屏蔽该信号时保留它。线程定向发送查被指定线程。参见
  [Linux v6.12 忽略判定](https://github.com/torvalds/linux/blob/v6.12/kernel/signal.c#L97-L105)
  与[共享队列领取](https://github.com/torvalds/linux/blob/v6.12/kernel/signal.c#L588-L601)。
- 到期直接交付 EAGAIN。若到期先胜出，下一次运行捕获或系统调用会撤销旧
  等待兴趣，晚到信号仍属于正常挂起集合。其他未屏蔽信号进入处理函数时，
  该调用返回 EINTR，即使指定 SA_RESTART。捕获后已经丢弃的信号沿原期限
  重新等待。实时排队、pthread 取消、作业控制及跨实例发送另行验收。
  参见 [Linux v6.12 等待实现](https://github.com/torvalds/linux/blob/v6.12/kernel/signal.c#L3412-L3496)
  和 [sigwaitinfo(2)](https://man7.org/linux/man-pages/man2/sigwaitinfo.2.html)。

## 等待信号

F13-C7 使用 [无限期限](mwh_context_deadlines.md) 实现 Linux x86-64 pause (34)
与 rt_sigsuspend (130)。旧内核缺少该能力时返回 ENOSYS。若已用尽每线程八层帧，
新的信号等待返回 EAGAIN，避免在无可用返回帧的处理函数中进入无限等待。

- pause 保持当前掩码。rt_sigsuspend 要求八字节 Linux 内核掩码，先完整复制，
  再清除 SIGKILL、SIGSTOP 位。单一 broker 在更换掩码、检查挂起项和提交等待
  之间串行处理本实例的信号。已有可递送项直接进入信号路径，提交失败恢复旧掩码。
- 等待期间使用临时掩码判定线程及进程定向信号的可递送性。屏蔽的信号保留挂起，
  忽略的信号不能完成等待。中断被领取后若动作转为忽略，沿用复制的临时掩码重新
  登记。若重新登记失败，恢复原掩码并复查可递送项。
- 处理函数运行掩码是等待掩码、动作掩码及通常的自屏蔽位之并集。
  ucontext 保存等待前的掩码。rt_sigreturn 按用户最终编辑的掩码恢复。
  两个调用在捕获信号后均返回 EINTR，SA_RESTART 不使其自动重试。
  参考 [Linux 信号等待](https://github.com/torvalds/linux/blob/v6.8/kernel/signal.c#L4358-L4398)
  与 [sigsuspend 接口](https://man7.org/linux/man-pages/man2/sigsuspend.2.html)。

## SA_RESTART 与 futex

F13-C4 在实际选中的信号动作带有 SA_RESTART 且等待未指定超时时，对
FUTEX_WAIT 和 FUTEX_WAIT_BITSET 的已支持形式重启。入队前和入队后的中断共用
同一判据。构造处理函数帧前将 x86-64 保存的 RIP 回退至两字节 SYSCALL，
保留原调用号和参数。处理函数能在 ucontext 中修改这一现场。rt_sigreturn
按最终现场恢复，重新执行的调用以新 token 再次检查地址、期望值和队列。
处理期间若字值改变，原调用可得到 EAGAIN。

未设 SA_RESTART 或显式指定了相对、绝对超时时，处理函数看到系统调用后的
RIP 与 -EINTR。已完成的操作及纯计算现场保留原值。若等待被领取后对应动作已改为
忽略，broker 使用原期望值、地址和原单调期限再次比较入队，真实返回竞争或过期结果。
参考 [Linux futex 等待实现](https://github.com/torvalds/linux/blob/v6.8/kernel/futex/waitwake.c#L653-L681)
和 [x86 信号现场](https://github.com/torvalds/linux/blob/v6.8/arch/x86/kernel/signal.c#L218-L235)。

## 备用信号栈

F13-C5 的 Linux x86-64 `sigaltstack` 使用 24 字节 stack_t。登记属于当前线程，
主线程和共享地址空间的新 pthread 从禁用状态开始。启用的区间需在受控用户地址
窗口内且大小至少 2048 字节。登记时校验地址算术，写帧时验证实际目标映射。
线程退出时清除登记，内存生命周期由应用负责。

- 查询使用 op22 获取真实 RSP，普通备用栈按 `(ss_sp, ss_sp + ss_size]` 判断
  SS_ONSTACK。在栈上修改返回 EPERM，错误标志返回 EINVAL，过小返回 ENOMEM。
  输入先于旧值输出复制。旧值写回 EFAULT 时保留已生效的新登记。
- SA_ONSTACK 的首次递送切换到栈顶。已处于该区间时，嵌套帧在当前 RSP
  以下保留 red zone 和对齐。没有备用栈时沿当前栈递送。若帧越过该栈底部或
  用户映射不可写，按坏帧终止实例。
- ucontext 的 uc_stack 保存递送前登记。SS_AUTODISARM 在进入处理函数时
  解除登记，嵌套帧仍检查活动栈的物理区间。按
  [Linux v6.12 x86-64 返回顺序](https://github.com/torvalds/linux/blob/v6.12/arch/x86/kernel/signal_64.c#L239-L249)，
  rt_sigreturn 使用 restorer 的实际 RSP 尝试应用 uc_stack，再恢复 GPR。
  仍在普通备用栈上时禁止改写登记。在普通线程栈上可应用有效编辑。
  无效的配置编辑保留当前登记。备用栈选择与
  SA_RESTART 的恢复点选择相互独立。

参考 [Linux 登记与恢复实现](https://github.com/torvalds/linux/blob/v6.8/kernel/signal.c#L3956-L4039)
和 [sigaltstack 接口](https://man7.org/linux/man-pages/man2/sigaltstack.2.html)。

## 帧及返回

帧以 Linux x86-64 内核 ABI 编码，包含 restorer、ucontext、128 字节 siginfo
和传统 FXSAVE64 区域。入口栈遵守 SysV 对齐，保留被中断栈的 128 字节 red
zone。信号信息记录 SI_USER 或 SI_TKILL、发送进程的虚拟 PID 和虚拟 UID 1000。
[进程继承](mwh_linux_processes.md)复制处置方式、掩码与备用栈，子进程的挂起队列为空。
handler 使用重置后的浮点环境，被暂停的 x87/SSE 状态保存在用户帧。
帧布局参考 [Linux v6.8 x86-64 源码](https://github.com/torvalds/linux/blob/v6.8/arch/x86/kernel/signal_64.c)
及锁定的 glibc 头文件。XSAVE 扩展和可选 DAZ 受 F13-C1 现场档约束。

rt_sigreturn 使用当前线程最内层活跃帧、实际 RSP 和新捕获的 token。broker
复制整帧后校验位置、固定 ABI 字段及浮点格式，恢复可编辑的用户 GPR、
RIP/RSP、RFLAGS、x87/SSE 与信号掩码，FS 沿当前线程值。
用户帧中的字段无法转移 token 或镜像身份。内核仍检查最终恢复的目标地址、
权限、RFLAGS 和 MXCSR。坏帧以 SIGSEGV 对应的状态 139 结束当前实例。
退栈恢复掩码时，会继续递送新解除屏蔽的挂起项。

## 文件描述符等待

eventfd 和本地套接字的阻塞读写在等待前和停驻后使用同一信号重启规则。只有捕获到实际
处理函数、未发生数据转移且原始 syscall 号匹配时，SA_RESTART 才能回退指令。
返回后重新查找原 FD。具体生命周期见[文件描述符契约](mwh_linux_descriptors.md)。

poll、ppoll、epoll_wait、epoll_pwait 和 epoll_pwait2 在无就绪且未超时的等待中被处理函数打断时返回 EINTR。
临时掩码在就绪和超时返回前恢复。被信号打断时，处理函数沿用临时掩码叠加处置，
可编辑的帧保存原掩码。具体时限及竞争顺序见[文件描述符契约](mwh_linux_descriptors.md)。

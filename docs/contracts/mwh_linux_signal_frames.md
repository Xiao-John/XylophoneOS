# MWH Linux x86-64 信号帧

F13-C2 在用户态 broker 使用 [F13-C1](mwh_context_frames.md) 的现场接口。
启动时查询 op21，旧内核上的线程消费者继续工作，新信号发送、pending 查询和
rt_sigreturn 返回 ENOSYS。Linux 信号号、队列和帧布局留在用户态。

## 发送与递送

- kill 只接收本实例正 PID，tkill 和 tgkill 只接收该实例的活虚拟线程。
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
- 已可递送的信号可在进入字等待前阻止入睡。参数、值和期限有效时返回 EINTR
  并进入处理函数。支持 [F13-C3](mwh_context_interrupts.md) 时，broker 可请求
  已知且未屏蔽的目标线程在调度点递送，或者领取已登记字等待并以 EINTR 恢复。
  普通唤醒先胜出时保留其返回值。SA_RESTART 可通过 sigaction 保存、查询，
  此档没有 broker 自动重启。备用信号栈、同步异常翻译和线程取消独立推进。

## 帧及返回

帧以 Linux x86-64 内核 ABI 编码，包含 restorer、ucontext、128 字节 siginfo
和传统 FXSAVE64 区域。入口栈遵守 SysV 对齐，保留被中断栈的 128 字节 red
zone。信号信息记录 SI_USER 或 SI_TKILL、实例 PID 1 和虚拟 UID 1000。
handler 使用重置后的浮点环境，被暂停的 x87/SSE 状态保存在用户帧。
帧布局参考 [Linux v6.8 x86-64 源码](https://github.com/torvalds/linux/blob/v6.8/arch/x86/kernel/signal_64.c)
及锁定的 glibc 头文件。XSAVE 扩展和可选 DAZ 受 F13-C1 现场档约束。

rt_sigreturn 使用当前线程最内层活跃帧、实际 RSP 和新捕获的 token。broker
复制整帧后校验位置、固定 ABI 字段及浮点格式，恢复可编辑的用户 GPR、
RIP/RSP、RFLAGS、x87/SSE 与信号掩码，FS 沿当前线程值。
用户帧中的字段无法转移 token 或镜像身份。内核仍检查最终恢复的目标地址、
权限、RFLAGS 和 MXCSR。坏帧以 SIGSEGV 对应的状态 139 结束当前实例。
退栈恢复掩码时，会继续递送新解除屏蔽的挂起项。

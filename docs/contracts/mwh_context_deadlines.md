# F13-C6 · 受控上下文的可中断期限等待

## 目标与范围

旧 op17 需要目标可读的对齐字，并随映射失效。op20 挂起 broker 自身。
休眠线程需要一条独立于字地址和请求 watchdog 的路径，等待期间同一 broker
仍需服务其他线程。沿用每线程一项等待、一次领取、所属 CPU 发布的机制。
内核只解释绝对单调期限、到期返回值和捕获类型。Linux 的时钟选择、
剩余时间、掩码、errno 与重启决策属于用户态。

## ABI 与兼容

沿用 sys128 request v1/96 字节。未列出的输入、保留字段和 RDX 必须为零。
新操作适用已有的请求形状、地址和主体检查。

| 操作 | 输入 | 成功结果 |
|---|---|---|
| 27 query_deadlines | RSI 指向 16 字节对齐的 information_deadlines | 输出 v6、160 字节、features=127。前 144 字节为 information_interrupts 布局。offset144 为 u64 infinite，offset152 为 u32 deadline_event=3，offset156 保留 u32 为零 |
| 28 context_delay | binding、已交付的 token、timeout_ns 为绝对单调纳秒期限，value 为到期 RAX，RSI=0 | 消费 token，原线程进入无地址期限等待 |

期限 `~u64{0}` 表示无限，等待显式中断或生命周期终止，用户态用于
[pause 和 rt_sigsuspend](mwh_linux_signal_frames.md)。到期时内核将 value
直接交付目标线程。入队时已到期返回 timeout，保留 token 供 broker 完成。
旧查询与结构大小保持原值。op26 的 interrupt_event v2 增加
`kind=3` deadline_wait，仅有成功提交 op28 的 broker 会收到该类捕获。
与 kind=2 同样清零 number 和 arguments。op3 继续只取 syscall。
SDK 经 available_deadlines 独立发现，旧内核可继续使用既有能力。

## 生命周期

- 只有启用了多上下文的已确认绑定、匹配 broker、镜像和目标线程的活跃 token
  能够提交 op28。检查用户返回现场和等待代次容量，失败保留原请求。提交成功
  取消该 token 预备的子上下文，注销请求 watchdog，采用新的等待代次。
- 期限等待没有字键，字 wake、页面保护改变或注销不构成其完成条件。
  期限到达和 op25 中断在同一个内核门下竞争。中断先领取时移除原等待，发布
  新捕获 token。已提交的到期结果先胜出时保持原值，后续按运行现场捕获。
- 重复的捕获请求可合并。每线程只占用原有单个等待槽，停机、撤销、代理消失
  或进程退出经过与字等待相同的回收路径。请求 token 不跨线程、镜像或绑定复用。
  回滚时先停用依赖 op28 的实例，再更换配套内核和 SDK。

关联 [字等待](mwh_context_waits.md)、[异步捕获](mwh_context_interrupts.md) 与
[Linux 信号帧](mwh_linux_signal_frames.md)。

## Linux 休眠消费者

- 发现 deadlines 且可异步捕获后支持 Linux x86-64 nanosleep (35) 和
  clock_nanosleep (230)。后者支持 CLOCK_REALTIME、CLOCK_MONOTONIC 和相对或
  TIMER_ABSTIME 绝对模式。相对时间从单调时钟起算。绝对墙钟使用与
  FUTEX_WAIT_BITSET 相同的有界采样转换，等待中不跟踪新的墙钟校准。
  超出本档的时钟或标志、负数和无效纳秒、超出可表达范围的期限明确报错。
- 读取请求时复制完整 timespec。已到期的休眠直接完成。相对休眠中断时，
  若提供了剩余时间地址，在递送前以当前单调时间计算余额并重新校验写回。
  地址无效返回 EFAULT。正常到期和绝对休眠均不写剩余时间。等待期间
  broker 保留截止时刻和输出地址，目标映射仍由应用管理。
- 入队前已有可递送信号和入队后中断采用相同 Linux 语义。已捕获的信号
  如果在递送前改为忽略，使用原期限继续休眠。处理函数介入后返回 EINTR，
  即使设置 SA_RESTART 也不重启此类休眠。正常到期已胜出时保留成功结果。
  参见 [clock_nanosleep](https://man7.org/linux/man-pages/man2/clock_nanosleep.2.html)
  与 [Linux 高精度休眠](https://github.com/torvalds/linux/blob/v6.8/kernel/time/hrtimer.c#L1900-L1996)。

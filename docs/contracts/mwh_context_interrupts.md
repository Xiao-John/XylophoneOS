# F13-C3 受控上下文异步捕获

本能力建立在 [字等待](mwh_context_waits.md) 和 [现场读写](mwh_context_frames.md)
上。broker 已能恢复被 SYSCALL 捕获的线程。正在运行的目标和已登记的字等待
需要通用的捕获入口，由调度器保存用户现场或领取等待结果。Linux 信号号、
掩码、EINTR 与处理函数继续由用户态解释。

## 发现与请求

sys128 保持 request96 以及 op0–23。未列出的请求字段和 RDX 为零。操作如下。

| op | 输入 | 成功 |
|---|---|---|
| 24 query_interrupts | RSI 指向 16 字节对齐的 information_interrupts | 输出 v5、144 字节，features=63。前 128 字节沿用 frames 字段顺序。offset128/132 为 u32 event_bytes=144、interrupts_per_context=1，offset136 为保留 u64 |
| 25 context_interrupt | binding，value=完整原生 TID，RSI=0 | 0 表示已受理，或已有同线程捕获可供 broker 处理 |
| 26 receive_interrupts | binding，RSI 指向 8 字节对齐的 interrupt_event | 输出 v2、144 字节事件及一枚有界、单次 token |

新事件的前 128 字节沿用 event 字段顺序，头为 version=2、size=144。
offset128 为 u32 kind，0 是 syscall，1 是可运行用户现场，2 是被领取的字等待。
使用 [F13-C6](mwh_context_deadlines.md) op28 后，3 表示被领取的无地址期限等待。
offset132/136 的 u32/u64 保留字段为零。异步事件的 number 与 arguments 为零，
现场从 op22 读取。op3 只接收普通 syscall 的 v1 事件。op26 统一消费所有类型，
按既有 token 顺序选择，输出失败保留待接收状态。op20 观察两种接收方式的待处理
事件，新 broker 启用异步后配合 op26 使用。

## 调度、权限和值

op25 只允许已确认绑定的指定活 broker，以既有 PID、镜像代次和完整 TID
定位该目标的线程。越界身份按 denied 或 stale 返回。不存在、已退出或已换代
的身份不会影响后续线程。受理粒度为每线程一个请求，多次可合并。

- 运行或可运行线程在实际调度安全点捕获用户寄存器和 FPU。跨 CPU 请求只投递
  调度通知。首次运行线程使用已建立的入口现场。普通 syscall 先陷入时，复用其
  事件，交给 broker 判断递送。已有捕获时保留原 token、现场和截止期。
- 已登记的字等待在内核锁内与 wake、超时、映射失效共用单次领取。中断胜出时
  停用等待记录，建立新的等待代次和异步 token，旧唤醒无法覆盖。正常终态先
  胜出时保留它写入的返回值，随后可取得 kind=1 的现场。
  broker 已提交 complete 或 restore、所属 CPU 尚未发布结果时，新请求也可排队，
  由所属 CPU 先发布结果，再捕获新的现场。
- 现场与原 token 使用同样的 copy、snapshot、restore、complete 和退出规则。
  kind=1 必须保留被暂停现场的 RAX。kind=2 的 broker 可提供本地等待的中断
  返回值。失败的输入和输出均沿用既有接口边界，资源耗尽不会假报捕获。
  撤销、退出、代理消失与 watchdog 使用原执行域的回收和失效路径。

旧内核查询失败时，broker 继续系统调用返回点递送。验证针对实际无 syscall 的
计算线程以及已登记的同域字等待。用户态的重启判据见
[Linux 信号帧](mwh_linux_signal_frames.md)。线程同步故障和非执行域等待继续单独验收。

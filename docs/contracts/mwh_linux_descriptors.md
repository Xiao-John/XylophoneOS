# MWH 的 Linux 文件描述符与就绪等待

适用于当前 x86-64 动态实例。Linux 文件描述符表、等待者与订阅由同一个
用户态 broker 串行维护。底层文件访问仍使用该实例的 Files 会话，控制台使用
继承的原生输出流。内核接口沿用 sys128。实现入口为
[broker.cpp](../../src/user/mwh/broker.cpp)、
[linux_descriptors.hpp](../../src/user/mwh/linux_descriptors.hpp) 和
[linux_threads.cpp](../../src/user/mwh/linux_threads.cpp)。

## 槽位与打开文件描述

每个进程有 256 个槽位，每实例共用 256 个打开文件描述。关闭释放槽位，复用递增 64 位
generation。每次独立打开取得新的 32 位身份，二者均拒绝回绕。槽位耗尽
返回 EMFILE，有空槽但描述池已满返回 ENFILE。所有别名共享打开文件描述中的
偏移和 O_NONBLOCK，各自保留 FD_CLOEXEC。用于 fstat 的身份是实例内合成值，
同一路径重新打开可得到不同值。仍须独立考虑原生服务的句柄上限。

| Linux 调用 | 本组行为 |
| --- | --- |
| dup、dup2、dup3 | 最低空槽或指定位置。dup2 同槽先检查源，dup3 同槽拒绝。替换先保留源再释放旧描述 |
| fcntl | F_DUPFD、F_DUPFD_CLOEXEC、F_GETFD、F_SETFD、F_GETFL、F_SETFL。后者只允许变更 O_NONBLOCK |
| openat、read、pread64、lseek | 私有根内只读文件，偏移 0 至 2³²−1，read 按实际成功字节推进，pread64 独立定位 |
| close、fstat、newfstatat、mmap | 按打开文件描述识别。最后引用释放其唯一 Files 引用。私有映射仍按建立时拷贝 |
| write、writev | stdout/stderr 别名指向原生流。遵守原生 256 字节短写，内部启动通道不作为 Linux 输入暴露 |

约定参照 [dup(2)](https://man7.org/linux/man-pages/man2/dup.2.html)
与 [F_SETFL](https://man7.org/linux/man-pages/man2/F_SETFL.2const.html)。
[fork 继承](mwh_linux_processes.md)覆盖控制台、普通文件、管道、eventfd 及同一实例
的 AF_UNIX 流式和有序分组 socketpair。
父子进程独立关闭槽位，最后一个引用释放对象。[execve](mwh_linux_processes.md#execve)
在新映像提交成功后关闭本进程带 FD_CLOEXEC 的槽位，保留其余别名及共享偏移。
失败返回原程序时保留全部槽位。持久化目录仍待验收。

[posix_spawn 启动助手](mwh_linux_processes.md#posix_spawn)在同样的继承范围内
使用独立槽表。支持 glibc 通过 close、dup2、fcntl 与只读 openat 组合文件动作，
包含同号 dup2 清除 FD_CLOEXEC。助手失败时关闭其自身的全部引用。

## eventfd 与阻塞 I/O

eventfd 和 eventfd2 支持初值、NONBLOCK、CLOEXEC 和 SEMAPHORE。
计数上限为 2⁶⁴−2，写入全一值返回 EINVAL。允许写零。写缓冲长度要求为 8，
读缓冲至少 8，成功传递 8 字节。普通读取清零，信号量读取减一。
计数已被成功读取后若目标复制失败，返回 EFAULT，计数仍已扣除。
参见 [eventfd(2)](https://man7.org/linux/man-pages/man2/eventfd.2.html)
及 [Linux 6.12 计数实现](https://github.com/torvalds/linux/blob/v6.12/fs/eventfd.c)。

阻塞操作在 op28 停驻前保留描述，实例最多 256 个阻塞引用。线程同时至多
一项调用。等待中的写使用提交时的计数，读保留原目标地址。对端操作改变计数
后利用 op25/26 捕获目标并复查条件。多个等待者竞争同一结果时，未取得结果的
等待者继续停驻。关闭或复用最初的 FD 不会改写已经等待的对象。结束或组退出
释放独立引用，最后一个别名关闭后仍须等待在途引用结束。

就绪与信号合流时，成功转移的数据优先。无转移且捕获有效处理函数时通常返回
EINTR。SA_RESTART 将原始 syscall 号与指令重启点写入可编辑信号帧，处理函数
返回后按当时的 FD 表重新进入。超时及信号细节见
[信号帧契约](mwh_linux_signal_frames.md)。

## poll

每个线程最多 256 项。停驻前复制 fd 和 events、记录槽位代次并清零 revents，
只回写 revents。负数 FD 忽略，无效或已复用槽报告 POLLNVAL。普通文件可读写
就绪，具体操作仍检查访问模式。stdout 和 stderr 报可写，私有输入通道报
POLLERR。eventfd 的读写就绪由计数决定。重复条目逐项计数。

timeout 是有符号毫秒。零直接查询，正值换算为绝对单调时限，负值无限等待。
op28 先到期会直接向目标返回零，随后收到的运行中捕获不再访问旧数组。
无就绪项时的用户处理函数返回 EINTR，包括 SA_RESTART。等待期间并发修改
数组或关闭同一 FD 属于本 profile 固定的快照行为，不推定所有平台相同。
参见 [poll(2)](https://man7.org/linux/man-pages/man2/poll.2.html)。

## epoll

epoll_create、epoll_create1、epoll_ctl、epoll_wait、epoll_pwait 和
epoll_pwait2 使用 x86-64 的 12 字节事件布局。每实例合计最多 256 个登记项，
耗尽返回 ENOSPC。可监听 eventfd、管道和本地套接字，支持 IN、OUT、ERR、HUP、ET、ONESHOT。
普通文件拒绝登记，嵌套 epoll 返回 EOPNOTSUPP。
poll 也可等待已有就绪项的队列。

登记键包含队列身份、目标打开文件描述身份和登记时 FD。订阅本身不持有目标。
当别名仍存活时，复用同一数字的另一描述可独立登记。最后引用释放使旧项失效。
同一队列对就绪登记项轮转。计数写入通知读方，读取通知写方；ET 合并尚未
消费的通知，ONESHOT 只在成功写出完整事件后停用，MOD 可重新启用。
后续事件复制失败时返回已成功写出的个数。首项失败保留待取事件。

等待者保留队列描述。ADD、MOD 或目标就绪会触发复查。竞争者中一人消费后，
其他人按原时限重新停驻。被捕获的有效信号与超时遵循 poll 的规则。
内核直接返回超时后，broker 在该线程下一次陷入或运行中捕获时释放旧引用。
最后别名已关闭的到期队列还会在就绪通知或资源压力时请求捕获，期间可能短暂占用
描述或登记额度。轮转针对登记项，线程之间没有严格公平保证。

接口参考 [epoll(7)](https://man7.org/linux/man-pages/man7/epoll.7.html)、
[epoll_ctl(2)](https://man7.org/linux/man-pages/man2/epoll_ctl.2.html)
和 [epoll_wait(2)](https://man7.org/linux/man-pages/man2/epoll_wait.2.html)。

## 本地流与半关闭

每实例最多 64 对 AF_UNIX、SOCK_STREAM、protocol 0 的已连接端点。创建可附
SOCK_NONBLOCK 和 SOCK_CLOEXEC。先预留两个描述和 FD，成功写回两项后一起发布。
每向独立 2048 字节队列，按实际容量短读写。流支持 read、write、最多 16 项的
readv、writev，以及地址参数为空的
sendto、recvfrom，调用级 DONTWAIT、发送 NOSIGNAL 及接收 PEEK。跨环边界的
两段都复制成功才推进队列。若第二段复制失败，先前写到用户缓冲的字节仍可能可见。

shutdown 可关闭任一方向。已入队数据可读完，之后读返回零。对端不再接收时，
非空写返回 EPIPE，并按线程掩码、处置与 MSG_NOSIGNAL 决定 SIGPIPE。
最后一个别名和阻塞引用都释放时才关闭该端点。同一描述的在途读写持有独立引用。
实际进展和 EOF 均可完成被捕获的调用。无进展且处理函数允许重启时，沿用
eventfd 的信号帧规则。阻塞期间保留用户地址，发生传输时才复制负载。

poll 和 epoll 可混合监听 eventfd 和本地套接字。读端有数据或已关闭时报 IN，
读方向关闭时报 RDHUP，双向关闭时报 HUP。写可立即完成或返回 EPIPE 时报 OUT。
还提供 RDNORM、WRNORM 和 WRBAND。通知后重查每个等待者自己的条件。

接口参照 [socketpair(2)](https://man7.org/linux/man-pages/man2/socketpair.2.html)、
[shutdown(2)](https://man7.org/linux/man-pages/man2/shutdown.2.html)、
[send(2)](https://man7.org/linux/man-pages/man2/send.2.html) 与
[Linux 6.12 的 Unix 就绪处理](https://github.com/torvalds/linux/blob/v6.12/net/unix/af_unix.c#L3036-L3077)。
socketpair 的两端均属于同一实例。fork 只增加两端各描述的别名，继承端共享双向
队列、分组边界、关闭方向和在途附件。队列中已有的数据和附件只能被消费一次。
对端已关闭时仍可继承存活端，读完余下数据后返回 EOF。进程退出会释放其阻塞引用
和槽位，最后一份端点引用的释放可以唤醒其他进程的读写、poll 和 epoll 等待。

getsockname 和 getpeername 使用 x86-64 Linux 的 2 字节 AF_UNIX family 和
4 字节 socklen_t。未绑定的本地端及 socketpair 两端只返回 family。未连接的
端点查询对端返回 ENOTCONN。显示连接保留建连时的名字形式，普通路径以 NUL
结尾，抽象名以 NUL 开头且无额外尾字节。别名共享同一连接的名字。只复制用户
容量允许的前缀，成功时写回完整地址长度，零容量不访问地址缓冲区。负容量
返回 EINVAL，无法读写长度或地址返回 EFAULT。

## 显示连接

显式执行 `interactium-session /bin/mwh --x11 /bin/program [args]` 时，launcher
采用由父进程委托的 Interactium 会话，通过既有子任务准备回调给原生 broker
登记普通应用身份。Linux 目标仅在启动环境里取得 `DISPLAY=:0`。默认执行模式的
socket 和 connect 返回 ENOSYS。

- 显示模式只接受 AF_UNIX、SOCK_STREAM、protocol 0，允许 NONBLOCK 和 CLOEXEC。
  每个 socket 占一个本地套接字对槽位。连接前读写和 shutdown 返回 ENOTCONN。
- connect 只识别 `/tmp/.X11-unix/X0` 及其前置 NUL 的抽象地址。普通路径以首个 NUL
  或传入长度为界，抽象名严格匹配长度。每个 broker 只允许一个活动连接。
  其他显示地址或第二个连接返回 ECONNREFUSED。连接建立失败可重试。
- 双向队列、短读写、阻塞引用和就绪等待与本地流共用。支持无附件的
  sendmsg、recvmsg 和 FIONREAD。发送 SCM_RIGHTS 返回 EOPNOTSUPP，
  查询 SO_PEERCRED 返回 ENOPROTOOPT。显示套接字从创建起就不能被 fork 继承，
  包括未连接及其别名。最后一个别名和阻塞引用释放后归还显示会话。
- broker 每轮各处理一个连续的收发片段。所有线程停驻时，将下一次等待的绝对时限
  限制在当前单调时间加 10 ms 以内，保留原有较早时限。收到数据和腾出写空间会
  分别唤醒读写等待及相应的边沿订阅。对端断开后仍能读完队列，随后读返回 EOF，
  非空写返回 EPIPE。重连使用新 socket。

实现见 [linux_display.hpp](../../src/user/mwh/linux_display.hpp) 和
[原生桥接口](../../src/user/mwh/x11_bridge.hpp)。这条通道只传输显示字节流，
通用 Unix 路径服务、跨实例 FD 传递及桌面协议覆盖范围另行验收。

## 消息、身份与 SCM_RIGHTS

sendmsg、recvmsg 按 x86-64 的 56 字节 msghdr 解码。至多 8 个 iovec，
总负载至多 4096 字节，实际传输仍受队列剩余空间约束。发送控制区上限为
4096 字节，仅接受 SOL_SOCKET 的 SCM_RIGHTS。每次合并为一批，至多 8 个
普通文件、memfd、管道端点或 eventfd 引用，每向至多 4 批待取，满批返回 ENOBUFS。
流式发送附件需要至少一字节负载。拒绝转送套接字、控制台及 epoll 队列。
socketpair 的两端在创建时保存同一份 SO_PEERCRED。fork 后查询仍返回创建进程
的虚拟 PID，UID 和 GID 均为 1000。启动辅助向量和 getuid 等调用取自同一份配置。

同一实例的进程可以通过继承的端点传递普通文件、管道端点及 eventfd。发送方
关闭原 FD 后队列继续持有引用。接收方使用自己的空闲槽位，已占用的同号 FD 保持
原值。memfd 的[共享页](mwh_shared_pages.md)归属于创建它的执行域绑定。任一方向
排队的附件含 memfd 时，fork 在复制槽位之前返回 EOPNOTSUPP。任一端在其他进程
仍有别名时，发送含 memfd 的整批附件同样返回 EOPNOTSUPP，先于等待队列空间。
其他进程归还这对端点的全部引用后可继续本进程内传递。

- 等待前快照消息头和向量，并为发送附件保留独立引用。成功后引用移交队列。
  中断、重新进入、复制失败、接收端关闭及退出都按当前归属释放。
- 流式接收最多读到第一批附件对应发送的末尾。消费该批首字节即取走全部附件。
  普通 read 或 recvfrom 消费相应字节时丢弃附件。MSG_PEEK 分配新的别名并保留队列。
- 接收时先计算完整 FD 列表，完成用户复制后再安装并消费。MSG_CMSG_CLOEXEC
  只设置新 FD。用户输出故障或 FD 不足返回 EFAULT 或 EMFILE，未消费的消息可重试。
  该有界实现采用整批交付。控制区过小时设置 MSG_CTRUNC，正常消费会丢弃整批，
  这点与 Linux 允许的部分交付有差异。

接口参照 [unix(7)](https://man7.org/linux/man-pages/man7/unix.7.html)、
[sendmsg(2)](https://man7.org/linux/man-pages/man2/sendmsg.2.html) 和
[recvmsg(2)](https://man7.org/linux/man-pages/man2/recvmsg.2.html)。

## 本地有序分组

SOCK_SEQPACKET 与流端点共用实例额度。每向至多 16 条记录、2048 字节和 4 批
附件。单包超过 2048 字节返回 EMSGSIZE。每次写需要完整包空间，普通可写事件
只表示还有记录槽和字节空间，阻塞发送会按实际长度重查。附权的空包也占记录槽。

一次接收只取一条记录。短读丢弃余下负载，recvmsg 报 MSG_TRUNC，调用方传入
MSG_TRUNC 时返回原始长度。MSG_PEEK 保留记录。空包与 EOF 的返回值都可为零，
通过队列和半关闭状态区分。零长度 write 会入队空包，零长度 read 保留队首，
容量为零的 recv 可以消费记录。未提供 MSG_EOR。
参照 [Linux 6.12 本地分组接收](https://github.com/torvalds/linux/blob/v6.12/net/unix/af_unix.c#L2263-L2378)。

## 带临时信号掩码的就绪等待

ppoll 和 epoll_pwait2 接受相对 timespec，空指针无限等待，零时限直接查询。
epoll_pwait 沿用有符号毫秒。三者的非空临时信号掩码均为 8 字节，忽略
SIGKILL 与 SIGSTOP 位。掩码指针为空时忽略大小。只在需要等待时启用临时掩码，
同一个代理串行检查就绪、待处理信号和停驻。信号帧深度耗尽且需要带掩码无限
等待时返回 EAGAIN。已就绪和零时限查询仍可完成。

带临时掩码的等待及需回写剩余时间的 ppoll 以无限 op28 停驻。代理每轮
检查最早的单调截止，空闲时使用 op20 等到该时间，到期时用 op25 请求捕获。
处理 op26 事件时重查就绪，再判定截止，最后检查临时掩码下的信号。
被其他线程抢先消费或信号已忽略时沿用原绝对时限重挂。就绪、错误和超时
在恢复原掩码后再递送信号。等待中被处理函数打断返回 EINTR，SA_RESTART
不会重启这类操作。处理函数进入时使用临时掩码叠加处置，帧保留等待前的掩码。

原始 ppoll 尝试写回剩余时间。输出不可写时保留原调用结果。epoll_pwait2
不改写 timespec。这里接受纳秒单位，真实唤醒精度取决于调度和时钟。

实现参照 [ppoll(2)](https://man7.org/linux/man-pages/man2/poll.2.html)、
[Linux 6.12 剩余时间回写](https://github.com/torvalds/linux/blob/v6.12/fs/select.c#L275-L341) 和
[epoll_pwait2](https://github.com/torvalds/linux/blob/v6.12/fs/eventpoll.c#L2326-L2371)。

## 匿名内存文件与共享视图

memfd_create 接受 MFD_CLOEXEC、MFD_ALLOW_SEALING 及不超过 249 字节的名称。
每实例 32 个对象，每个至多 16 MiB。代理在原生高地址窗口末尾为对象分配
独立地址段，按文件增长逐页建立内存。物理页、页表、区域和进程树另行计费。
旧系统无法确认[初始 NONE 和共享页能力](mwh_shared_pages.md)时返回 ENOSYS。

- 普通读写、pread64、pwrite64、readv、writev、lseek 和 fstat 复用同一文件身份。
  顺序调用推进打开文件描述的偏移，定位调用保持偏移。单次传输至多 4096 字节，
  向量至多 16 项。poll 视作普通文件，epoll 拒绝登记。
- ftruncate 扩展、跨空隙写入及截断后再扩展的空白区读回零。建立新页失败
  时撤回本次增加的页。缩短到现存共享视图内返回 EBUSY，跨越 EOF 的映射
  返回 EOPNOTSUPP。对截断造成的访问故障还没有 Linux SIGBUS 语义。
- 仅支持文件范围内整页、非固定地址的映射，权限为 NONE、R 或 RW。
  MAP_PRIVATE 按映射时刻复制。MAP_SHARED 直接共享同一物理页，代理持有源页，
  每个目标视图独立保留引用。关闭原 FD、传递附件、同号重开都不改变已有视图。
  最后一个打开文件描述和最后一个视图都释放后，归还代理源页和对象槽位。
- F_GET_SEALS、F_ADD_SEALS 支持 SEAL、SHRINK、GROW、WRITE 和 FUTURE_WRITE。
  没有 MFD_ALLOW_SEALING 的文件初始带 SEAL。WRITE 在有可写上限的共享视图时
  返回 EBUSY。FUTURE_WRITE 保留已有视图的写上限，同时拒绝新增可写视图和
  文件写入。新只读视图的权限上限由代理和内核共同检查。
- 阻塞消息的附带引用由当前等待持有。成功或取消时，在恢复调用或处理函数前
  释放相应引用。释放失败时终止实例。仅重新停驻的原调用继续持有原描述和附件。

实现见 [linux_memfd.hpp](../../src/user/mwh/linux_memfd.hpp)。语义参考
[memfd_create(2)](https://man7.org/linux/man-pages/man2/memfd_create.2.html)、
[F_GET_SEALS](https://man7.org/linux/man-pages/man2/F_GET_SEALS.2const.html)、
[Linux 6.12 的写权限上限](https://github.com/torvalds/linux/blob/v6.12/mm/shmem.c#L2837-L2843)
与[封印检查](https://github.com/torvalds/linux/blob/v6.12/mm/memfd.c#L229-L250)。

## 匿名管道

pipe 与 pipe2 创建一读一写两个打开文件描述，按对发布。每个实例最多 32 对。
支持 O_CLOEXEC、O_NONBLOCK。F_GETPIPE_SZ 返回 4096，F_SETPIPE_SZ 只接受
不超过现有容量的请求并返回该固定容量。FIONREAD 返回当前未读字节数。

- read、write 及最多 16 项的 readv、writev 共用 4096 字节环形队列。
  写请求总长在 PIPE_BUF（4096）以内时等待足够容纳整个请求的空间。
  更长请求允许短写。跨边界复制全部成功后才提交队列位置。
- 阻塞调用保存向量和打开文件描述，重挂沿用该快照。处理函数中断后的
  SA_RESTART 重新执行原指令。关闭或复用槽位不会把旧等待迁移给新描述。
- 最后写引用释放后读完队列得到 EOF，最后读引用释放后非空写返回 EPIPE
  并产生 SIGPIPE。排队的 SCM_RIGHTS 和阻塞操作都计入端点寿命。
  读端可同时呈现 IN 和 HUP，写端可同时呈现 OUT 和 ERR。
- 混合 poll、epoll 支持水平触发、边沿触发和 ONESHOT。写入会再次通知读端，
  读取使满管道恢复可写时通知写端。固定容量和字节环不模拟 Linux 管道页数组。

实现见 [linux_pipe.hpp](../../src/user/mwh/linux_pipe.hpp) 和
[向量处理](../../src/user/mwh/linux_pipe_vectors.hpp)。语义参考
[pipe(2)](https://man7.org/linux/man-pages/man2/pipe.2.html)、
[pipe(7)](https://man7.org/linux/man-pages/man7/pipe.7.html) 与
[Linux 6.12 管道实现](https://github.com/torvalds/linux/blob/v6.12/fs/pipe.c)。

## 映射记录耗尽

mprotect 预检整个范围，按页提交并在失败时恢复先前权限。
munmap 在首个实际移除前遭到资源拒绝会返回 ENOMEM，原视图仍然有效。
已移除部分页后再失败则终止实例，避免把部分完成的操作作为可恢复错误交付。
验收在同一个实例内重复建立别名直至拒绝，核对中页拆分被拒、释放记录、
重新保护与移除、原内容保持及退出时回收。

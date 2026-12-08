# MWH 初版设计 · v0.2

日期：2026-12-06。设计基线：`4087c99acfee35bd5e59609a3db0a11b93b3c7a2`。
状态：P，初版设计与实施顺序；公共机制须经专项契约和 ABI 认领后实施。

2026-12-08 实现核对：F10 已锁定官方微信4.1.13.29；F11 静态执行域与 F12 页/TLS
已合入，F12 用户态动态消费者通过1/4 CPU的 Linux ld-linux/libc、true、echo和VM探针。
能力和剩余缺口见 [动态profile](../contracts/mwh_dynamic_profile.md)。当前产品仍在底座
阶段，F13多线程/进程和F14对象/事件为下一组；真实微信窗口/登录尚未验收。

## 1. 产品目标与第一版边界

MWH 是 XOS 上的 Linux x86-64 应用兼容环境，以用户实际在 Ubuntu 22.04 上运行的
`gnome-wechat` 安装为首个目标。F10 首先确认它对应的包、启动器、真正的微信主程序、
解释器和辅助进程；包名本身不足以确定客户端实现或依赖。应用 ELF 保持输入字节，
MWH 提供 Linux 运行语义和桌面服务适配。公共底座能力可供其他应用复用。

v0.1 产品验收：安装锁定版本、显示窗口、中文输入、完成正常登录、文本收发、
上传/下载普通文件、关闭并重新启动后读取应用自己的数据；退出后对象和预算回收。
最先交付静态 ELF 和动态多线程程序的垂直验证，再进入真实微信。
音视频通话、摄像头、屏幕分享、GPU 加速分别在后续版本验收。字体、剪贴板和
文件选择属于首版桌面闭环。已锁定官方微信4.1.13.29，功能依赖继续按实际角色与轨迹修订。

## 2. 架构决策

```mermaid
flowchart TB
    app[Linux ELF 进程树：主程序 / 辅助进程 / 私有 ld-linux 与库]
    kernel[XOS 通用执行域、陷入代理、线程 / VM / IPC / 等待]
    abi[mwh_abi_service：Linux ABI、进程表、FD 与等待状态]
    launch[mwh_launcher：版本、授权、预算和生命周期]
    desktop[mwh_x11_server + 桌面桥]
    services[Files / Net2 / Mobius / 计时与熵服务]
    launch --> app
    app -->|syscall / 异常| kernel
    kernel -->|受认证的单次请求| abi
    abi -->|能力对象操作| services
    abi -->|Unix socket / 共享缓冲| desktop
    desktop --> services
    abi -->|完成或继续等待| kernel
```

选择同 ISA 原生执行。Linux syscall 号码、结构体、errno、路径和设备语义由
`mwh_abi_service` 解释。ELF 解析和 PT_INTERP 装载由用户态 launcher/loader 完成。
内核负责捕获、主体认证、受控跨地址空间访问、阻塞与恢复，并提供必要的通用机制。
Linux 程序使用自身 Linux glibc/ld-linux；MWH 服务使用 XOS SDK。两套 libc 的
头文件、TLS、对象和产物分别构建并锁定。

首版每个 MWH 实例使用一个兼容服务进程、多个可独立等待的请求状态；阻塞 read、
futex 或网络操作挂到事件循环，处理器继续服务其他线程。应用进程保持独立地址空间，
线程按 1:1 映射。服务故障终止该实例并生成回执，重新启动从已提交持久状态恢复。

显示路线选择成熟 X server 的可复用核心加 Mobius 后端，先软件渲染。先证明小型
X11 测试程序、窗口与输入，再根据锁定客户端的扩展使用情况实现 XRender、SHM 等
必要能力。具体上游版本、许可材料和移植缺口在 F10/F15 锁定。若客户端只提供
Wayland 路径，按观测结果新增对应桥和依赖评审。

## 3. 基线判断

| 面 | 当前可复用依据 | MWH 仍需交付 |
|---|---|---|
| VM/装载 | F22 按需清零、文件页、共享页及私有 COW 的限定证据 | Linux 地址布局、mmap/mremap、brk、共享可写文件映射的完整语义 |
| GNU 运行库 | XOS 原生 GNU 静态/共享闭包 | 未修改 Linux ld-linux、auxv、Linux TLS 与调用入口 |
| 对象容量 | F23 pipe64、Files288/对象512 配置、IPC 可选16、Net2八普通会话 | Linux FD/Unix socket/memfd 对象层与实际应用峰值 |
| 网络 | Net2 TCP/UDP 和已有运行库路径 | Linux socket 语义、更多并发连接、应用实际 DNS/TLS |
| 并发/等待 | 单核线程机制、F24 SMP 与 F25 等待契约 | Linux clone/futex/信号与异步等待；实际四核资格 |
| 持久化 | Files/FatFs、现有事务和同步回归 | Linux 文件权限、锁、命名及应用卷崩溃恢复 |
| 桌面 | Mobius 与原生 Qt 的独立资格 | X11 服务、输入法、clipboard、文件对话框 |

初版设计基线源码未找到旧笔记中的 `syscall_entry_linux` 或 LSTAR 初始化；
后续 F11 已提供实际受控往返，旧实验保留其历史边界。旧材料把 MSR 初始化写为“syscall 可进入内核”，但同页记录
用户程序无输出；本设计以 ring 3 的可验证往返作为 F11 的完成条件。
“有 IPC 就满足 Mojo”“有线程就满足 Linux pthread”“有 FatFs 就满足应用文件语义”
都需要按下述契约补齐。旧文档的 700 MB 估算由整机预算和实际进程树采样取代。

## 4. F11：受控执行域与 syscall 代理

新增机制提案暂称 `execution_domain`、`trap_request`、`resume_token`，此处不分配编号。
必要性：未修改的 Linux ELF 直接执行 x86-64 `syscall`，用户态普通函数调用无法
捕获它；进程还必须只能访问授予兼容服务的对象集合。

- launcher 在 building 阶段把进程绑定到经过认证的代理端点和执行域，启动后绑定
  不可由应用自行替换。该域内所有可调用入口都执行相同准入规则，包括 `int 0x80`。
  Linux 编号与 XOS 编号分开解释；首版只接收 x86-64 Linux ABI，其他调用约定显式拒绝。
- x86 入口在 arch 中保存用户 RSP、RIP、RFLAGS、参数寄存器及返回状态，切到可信
  内核栈；对 canonical 地址、可执行返回地址、特权标志、FS/GS 与中断嵌套逐项验证。
  首版选择可验证的受检查返回路径，优化 `sysret` 作为后续独立改动。
- 通用请求至少绑定 domain generation、PID/TID、image generation、序号、捕获上下文
  和一次性恢复 token。用户态代理解释 RAX 与六个参数；内核不解析 Linux 请求结构。
- 一个线程至多一项执行中 syscall，token 只能完成一次；exit/exec、取消、代理退出
  使旧 token 失效。请求额度失败具有明确错误或终止结果，并保留清理进度所需额度。
- 应用指针由通用受控 copy/pin 操作访问。输入有长度与总字节上限，元数据先快照；
  输出对目标映射重新核验并预留写入资源。长期等待保留对象引用与复制的元数据，
  完成时按既定部分 I/O 语义写回，避免长期锁页和无限内核临界区。
- 应用只得到 Linux 视图的 FD/PID，不得到代理的 XOS capability。代理只拥有该实例
  授予的 Files 根、网络和桌面连接，实例之外的资源由 XOS 授权隔离。

先验证两个与微信无关的静态 Linux 程序、非法指针、未知 syscall、重复恢复、
代理死亡、线程退出以及原生入口绕过拒绝。每种事件核对资源回收与其他实例进展。

## 5. 用户态 Linux 语义

| 模块 | 首版设计与必须验收的行为 |
|---|---|
| ELF/加载 | 加载 PT_LOAD 与指定 PT_INTERP，构造 argc/argv/envp/auxv、随机字节和入口栈；报告实际可用的 HWCAP；保留 Linux ld-linux 的依赖解析。解释器与依赖从锁定私有 rootfs 取得。地址冲突、溢出、权限和映射失败在启动提交前回滚。vDSO 先选择有标准 syscall 回退的配置并验证目标行为。 |
| VM | 维护区间、backing、offset、访问权和保留/commit/驻留计数。处理 MAP_FIXED 替换、共享/私有、尾页、截断、SIGBUS、mprotect 与解除映射。匿名共享与 memfd 保持对象身份。可执行动态页按实例授权的 W→X 转换；实际需要双重映射或额外权限时显式定义。 |
| FD | Linux FD 表引用开放文件描述，后者保存共享偏移和状态；dup/fork/SCM_RIGHTS 共享描述，CLOEXEC 属于 FD。FD 复用带 generation，epoll 订阅绑定对象身份。close 与阻塞操作竞争、部分 I/O、非阻塞和错误码分别测试。 |
| Unix IPC | 实现 stream/seqpacket socketpair、SCM_RIGHTS、凭据和半关闭；凭据取认证进程映射。传递引用时先验证接收额度，整批安装并回收失败引用。Mojo 使用这些 Linux 原语，具体 Mojo 协议保持在应用中。 |
| 共享内存 | memfd、truncate、seal、mmap 共享同一 backing；跨进程映射、描述符关闭后存活和最后引用回收可观察。seal 检查覆盖全部写入入口。 |
| 进程/线程 | 区分 clone 的 VM/FILES/SIGHAND/THREAD 标志组合；fork 的 COW 与共享 FD、exec 的原子替换、wait 的单次回收分别实现。处理 TLS、set_tid_address/clear_child_tid、robust list 和线程退出。未知 clone 标志真实拒绝；clone3 的回退按目标 libc 行为验收。 |
| futex | 等值检查与入队须原子；private 用地址空间身份，shared 用 backing+offset，结合映射代次处理 unmap/复用。用户态代理负责 Linux 命令语义，通用 compare-and-park/wake 机制负责原子性，避免丢失唤醒。先覆盖目标实际用到的 wait/wake/bitset/requeue，PI 需求单列。 |
| 信号 | 维护进程/线程 pending、mask、disposition、altstack；支持运行线程异步递送及 sigreturn 的完整上下文校验。必须能中断纯计算线程和阻塞调用，按 syscall 语义处理 EINTR/restart。同步异常映射到正确的 Linux 信号。 |
| 等待 | epoll/poll、eventfd、timerfd、signalfd 共用对象就绪状态和单调期限；处理 LT/ET/ONESHOT、关闭、取消、FD 复用与背压。check-and-subscribe 解决检查后入睡竞态，F25 提供通用支撑。 |
| 文件系统 | 私有 rootfs 只读，home/cache/tmp 显式可写；实现 Linux cwd/dirfd、大小写、symlink、unlink-while-open、rename、锁和 fsync。/proc、/dev、/sys 仅发布实际提供的节点。应用数据库所需原子性和恢复由 F26 验收。 |
| 网络 | Linux socket对象映射 Net2 连接，地址族、选项、错误、DNS、阻塞与 poll 状态按目标覆盖。默认由 Linux 应用库完成 TLS；客体时间、熵和 CA 数据均来自版本化配置。 |

上述是实现清单，syscall 数量在锁定客户端轨迹与差分测试后收敛。trace 未出现的接口
仍可能在错误或恢复路径触发；矩阵逐项记录 implemented/tested/unsupported/unknown。

## 6. 桌面、会话和隔离

每个 Linux 顶层窗口由 X server 映射为 Mobius 窗口，维护焦点、尺寸、缩放、像素格式、
重绘区域和共享缓冲生命周期。输入桥先覆盖鼠标、键盘布局、组合键、中文预编辑和提交；
剪贴板采用显式数据传输、大小上限和所有者退出规则。文件选择通过受控桌面 broker
向应用授予选中文件的句柄/可见路径，路径字符串本身不授予宿主文件权利。
D-Bus、通知、托盘和 secret service 按实际目标消息提供明确子集及能力发现。

zygote 与 renderer 保持独立地址空间，角色策略只能缩减父级权利。Linux seccomp 若
为启动必需，按实际使用的过滤语义实现；不支持的必需隔离操作使该 profile 准入失败。
过滤器验证、不可扩大权限、继承、线程同步和全部调用入口均属于验收。UID/namespace
视图和 XOS 实际对象权利共同维护；只改变虚拟 UID 不能完成对象隔离。

## 7. 4 vCPU / 8 GiB / 40 GiB 初始预算

以下为设计预算，不是微信实测峰值。用户的 Ubuntu 成功运行结果作为对照事实；
F10 采集准确版本和工作负载后调整各项，并保留总量约束。

| 整机物理内存桶 | 规划值 |
|---|---:|
| 宿主和虚拟化层（ECS 内嵌部署时） | 1.0 GiB |
| XOS 内核、设备、Files、网络及系统服务 | 1.0 GiB |
| 桌面、X11 桥、字体及显示缓冲 | 0.75 GiB |
| MWH 服务、Linux 库和应用进程树 | 3.25 GiB |
| 一个受限后台构建任务 | 1.0 GiB |
| 未承诺余量 | 1.0 GiB |
| 合计 | 8.0 GiB |

内嵌部署初始客体最多分配 6 GiB，其内部五项业务预算合计 6 GiB，整机余量留在宿主；
原生部署可把宿主桶转入系统余量。共享物理页只计一次，虚拟保留、commit、驻留、
服务元数据、DMA 与 cache 分项报告。达到预算优先拒绝新工作并回收该实例，
完成/关闭/等待路径须有独立进度保障。swap 不作为首版容量成立的前提。

40 GiB 磁盘初分：系统/宿主及工具 10 GiB，源码和单次构建区 8 GiB，锁定 runtime
及应用 5 GiB，用户数据 5 GiB，有界 cache/回执 4 GiB，保留可用 8 GiB。
部署前按实际占用检查这些桶；同时最多三棵本轮稀疏工作树（每棵128 MiB以内），
一个重构建，容器初始数量零。数据/cache 达限返回明确错误，诊断轮转保留失败摘要。

容量规划起点：应用树 16 个进程、总计128线程、单进程线程目标须高于已测66线程（原64目标已不足，登录后再冻结）、512 FD；
Linux 虚拟 socket 对象128、同时网络连接64、共享对象256、pipe64。它们是需要按
F10 收敛的上限目标。当前 Net2 全局8连接、每会话2连接、IPC16 grant、每进程16
native pipe引用等均低于部分目标；Linux对象可在用户态聚合，但实际 backing、
连接和额度必须端到端核算。每档导出 capacity manifest 和实测第一拒绝点。

F10首轮Ubuntu/Xvfb未登录采样已观察到含测试辅助程序的131线程、934 FD整树
最大值；这些属于采样下界及不同角色的合计。当前128线程规划尚不能冻结，须补齐
应用角色分别计数、GNOME和登录后测量，再决定容量档。
[输入与采样范围](../work_log/4c182b7a_mwh_f10_startup.md)。

单核先完成正确性；F24 完成后验 2/4 vCPU，记录可运行线程、CPU分布与交互尾延迟。
构建并发初始 -j2，之后按实测调整。设置4 vCPU不等于XOS已具备四核运行资格。

## 8. 首版交付顺序与通过条件

| 模块 / 独立 PR | 可演示交付及门槛 |
|---|---|
| F10 输入与对照 | 精确包/ELF/解释器/库哈希、进程树、启动参数、trace、资源峰值、图形协议和 sandbox 需求。用户交互记录只收验收计数。 |
| F11 通用捕获 | 两个静态 Linux 程序的 write/exit、未知调用与坏地址、入口隔离、代理退出和 token 单次恢复。 |
| F12 加载与文件视图 | 未修改 Linux ld-linux + libc 执行动态程序；TLS、mmap、文件打开、私有rootfs、清理和第二程序复用。 |
| F13 线程与进程 | pthread/条件变量/robust退出、fork/exec/wait、信号打断、实例角色隔离与 zygote 最小复现。 |
| F14 对象与事件 | socketpair+SCM_RIGHTS+memfd、共享映射和混合epoll；丢失唤醒、关闭/复用、额度拒绝、重复压力回收。 |
| F15 桌面 | X11小程序及目标首窗、中文输入、clipboard、文件选择、resize和窗口退出。 |
| F16 应用闭环 | 固定客户端正常登录与文本/文件收发；断网/恢复、关闭、重启及持久数据核验。 |
| F17 参考档 | 4/8/40整机预算、后台构建共存、10次冷启/退出、8小时消息/文件循环、异常恢复；输入到呈现 p95 初始目标100ms，超标记录瓶颈。 |
| F18 音频 | F29 PCM基础通过后，分别验播放、录音、设备失效与会话回收。 |

F11 与 F10 先启动；F12/F13/F14 各自使用最小 Linux 测试程序推进。
F24–F29 按消费者暴露的真实缺口分模块建设，F17 在同一镜像闭环验收。
每轮绑定 XOS commit、Linux输入清单、SDK/profile、镜像、工具、场景和容量。
结果分 passed_subset/failed/not_run；报告记录首个失败操作、错误、相关额度和回收。

## 9. 下一组可以直接实施的工作

1. 创建 `docs/contracts/mwh_execution_domain.md`，细化 trap/resume、memory access、
   async context delivery 的主体、结构、错误、预算及撤销，按 ABI 流程先发布认领。
2. 新增 `tests/fixtures/mwh/` 两个无 libc Linux x86-64 程序与运行/非法入口夹具；
   静态分析、入口执行与用户态代理分别记录，先闭合一条实际 write→return→exit。
3. 定义 `mwh_input_manifest.json` 和 Ubuntu 采样工具，从实际安装采集F10输入；
   轨迹同时覆盖启动、登录、收发、文件、断网及退出，并与静态依赖对照。
4. 以结果为依据冻结 Linux syscall/flag/ioctl 矩阵、上游 X server 版本和容量 profile，
   更新本设计 v0.2，再安排后续模块实现。

## 10. 来源与决策依据

- [XOS 原则](../xos_plan.md)、[底座与 MWH 路线](foundation_expansion.md)、
  [容量契约](../contracts/resource_capacity.md)、[SMP 基础](../contracts/smp_foundation.md)。
- 用户提供的《MWH 架构与 XOS 兼容性审查》（2026-11-14）及本地 P-1/截获分析为
  历史输入；本文保留用户态翻译、私有环境、X11优先和音频后置方向，更新底座判断。
- [Linux seccomp 文档](https://docs.kernel.org/userspace-api/seccomp_filter.html)：
  过滤、架构识别、继承和返回语义；它本身不等于完整 sandbox。
- [Linux futex2 文档](https://docs.kernel.org/userspace-api/futex2.html)：
  对比值、等待、时钟域及 shared backing 身份；Linux旧 futex 操作须另按目标ABI逐项测试。

v0.1 为设计产出；v0.2 根据F10–F12的源码和实际记录更新，微信XOS产品验收仍待F16。

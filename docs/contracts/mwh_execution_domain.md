# F11 · 通用执行域与陷入代理 v1

状态：implemented / 单线程静态探针切片。用于Linux x86-64程序的通用执行域；
内核不解释Linux syscall号码、文件格式或业务协议。资格见运行记录。
关联：[MWH设计](../plans/mwh_initial_design.md)、C01/C20/C22/C23/C25。

## 必要性和范围

现有用户态IPC只能由应用主动调用，不能捕获未修改程序的SYSCALL。
现有building-child写入不能作为运行中线程的无限制内存访问接口。
因此需要受认证的捕获、一次性恢复与受限copy机制；号码、Linux结构与errno留用户态。
第一切片只支持单线程受控子进程和一个独立代理；多线程/clone/exec/信号递送后续扩展，
第一切片遇此类请求由代理明确返回不支持，不能宣称完整Linux运行环境。

## 主体与准入

launcher先创建真实building子进程及代理进程。绑定操作仅允许控制者把其直接拥有的
building子进程绑定到活着的直接子代理；不允许自身代理、代理绑定成受控子进程或循环。
代理须通过自身调用确认绑定后才能start目标。绑定一次发布，目标不获得原生服务能力。
绑定记录保存controller、broker、target的内核身份和image generation；PID字符串
和应用声明无权限作用。控制者退出使其绑定撤销，目标终止；代理退出同样终止目标。

受控进程的SYSCALL走代理，INT80及其他可调用入口在分发任何原生操作之前检查执行域，
拒绝受控程序调用原生接口；兼容号与原生号严格隔离。普通XOS进程原有入口保持。
未知调用的-ENOSYS由Linux代理返回；非法入口按执行域终止原因记录。

## 状态机与进度

binding → broker_confirmed → running → trapped → delivered → running/exited。
任何非终态都可撤销到revoked；随后清理到dead。每个目标线程至多一个待处理请求，
每代理最多8绑定、系统最多16绑定（固定有界表）。
绑定阶段预留一个捕获槽及一个完成槽，资源不足拒绝绑定；已运行线程陷入不再申请
无界内存。代理等待队列不能挤占该线程完成/终止所需额度。令牌单调且不回绕。

代理receive只有在输出校验/准备成功后消费队列；坏输出不丢请求。每次delivery给出
一次性token，绑定target PID/TID、image generation、request sequence。
complete/revoke竞态只有一个胜者；重复、外域、已退出、已exec的token返回stale/denied。
代理阻塞不得持有内核锁，超时归属统一单调时钟。到期、控制者关闭及目标退出可使
请求失效，迟到完成不得唤醒后来的线程。

## 入口与返回

x86入口处理SYSCALL的RCX/R11、用户RSP及其余寄存器；可信内核栈来自当前线程，
禁止把用户提供的GS/FS当作内核元数据。STAR/LSTAR/FMASK与每CPU初始化、嵌套中断
以及异常入口共用审计；首版采用完整校验的IRET返回。

complete只允许改变RAX返回值；其余现场从内核保存帧恢复，包含syscall后的RIP、RSP
及允许的RFLAGS。校验canonical地址、用户段、可执行入口与映射权限，清除特权标志。
Linux参数为RDI/RSI/RDX/R10/R8/R9，号码为RAX；解释发生在代理。
后续信号上下文递送需独立契约，不能借complete写任意寄存器。

## 内存访问

copy仅在目标保持trapped/delivered且token有效时可用，允许broker读取目标输入或
写入目标输出，每次最多4096字节、单请求累计64 KiB。第一切片目标单线程，因此
同进程并发写不在该资格内；跨进程共享backing仍可能变化，代理复制后解析。
内核先验证range/overflow、权限、跨页映射及generation，再准备全部copyout资源。
失败不产生部分写入；不能用kernel address或非目标地址绕过权限。源目标别名、
页fault、只读、COW、unmap及撤销需定向测试。broker输出自身地址也按用户访问校验。
不在长期等待中固定应用页；全局4096字节复制缓冲与固定16槽表限制机制内存。业务I/O部分成功由代理返回字节数。

## ABI 认领与后续布局门

sys128 `sys_execution_domain` 的布局经 #556 合入，现已实现并导出SDK。
操作：query、bind、confirm、receive、copy、complete、revoke。
所有请求统一u32 version/size、u64 reserved头，精确尺寸、8字节对齐、保留位零。
请求和回复使用固定宽度字段；上下文快照必须单列x86_64 profile标签。
布局、错误、权限和旧内核行为如下；变更需另行版本化。

错误至少区分unsupported/shape/address/denied/stale/state/resources/timeout。
旧内核未知sys128的实际结果须由旧内核客体确定，SDK据实际query结果拒绝启用，
不能预设旧内核返回某个Linux errno。回滚先关闭实例，再换匹配SDK/内核。

## 验收与实施拆分

1. ABI细化：真实源码入口/生命周期审计、结构静态断言、旧内核拒绝行为。
2. 入口切片：两个静态Linux ELF，无libc；write→返回字节数→exit，未知调用负值。
3. 主体/内存：未确认代理、外部broker、原生入口绕过、跨页/坏地址、写只读页。
4. 生命周期：receive坏输出、重复complete、超时与迟到响应、代理/控制者/目标退出，
   额度触顶时另一实例继续前进，连续100次创建退出后资源回到基线。
5. 组合：普通XOS程序与受控程序同镜像运行，固定源码/SDK/工具/ELF/镜像哈希。

输出打印、ELF结构检查、宿主Linux执行和XOS ring3往返分别记结果。
构建manifest不自动赋予客体资格；固定产物的客体回执独立记录。

## v1 布局细化（F11 第一片）

`execution_domain_abi.hpp` 是固定宽度布局来源。sys128已分配，SDK须先query。
调用约定为原生INT80：RAX=128、RDI=96字节request、RSI=输出地址、RDX=0。
request必须8字节对齐，version=1、size=96、reserved=0。所有未用字段必须零；
形状错误不改变绑定、队列或调用方输出。结构为little-endian的x86-64 profile 1。

| request偏移 | 字段 | 字节 |
|---:|---|---:|
| 0/4/8 | version / size / reserved | 4/4/8 |
| 16/20 | action / flags | 4/4 |
| 24/32 | binding / token | 8/8 |
| 40/48 | target_pid / broker_pid | 8/8 |
| 56/64/72 | address / buffer / length | 8/8/8 |
| 80/88 | value / timeout_ns | 8/8 |

| action | 主体与输入 | 输出及语义 |
|---:|---|---|
| 0 query | 普通原生调用者，全部参数零 | 64字节information，完整输出后返回0 |
| 1 bind | controller；target_pid、broker_pid、timeout_ns | 返回正binding ID；RSI=0；timeout为每次陷入1..30000000000纳秒的相对上限 |
| 2 confirm | 指定broker；binding | RSI=0；一次确认后允许controller start |
| 3 receive | 指定broker；binding | 128字节event；非阻塞，未陷入返回again；同一事件仅能receive一次 |
| 4 copy | 指定broker；binding、token、address、buffer、length；flags=0读目标/1写目标 | RSI=0；成功返回length；length=1..4096，单token成功复制累计≤65536 |
| 5 complete | 指定broker；binding、token、value；flags=0恢复/1退出 | RSI=0；恢复只写RAX；退出时value必须是符号扩展的i32，发布真实exited状态 |
| 6 revoke | 原controller或broker；binding | RSI=0；撤销并终止目标，返回0；以后访问该binding为stale |

information偏移：0/4/8为头，16/20为profile/features（u32），24/28为
系统/每broker绑定数（u32），32/40/48为两档copy额度/最大timeout（u64），56保留零。
features bit0表示完整第一片已实现；保留位零，SDK查询成功且profile/feature匹配才启用。
event偏移：头0/4/8；16 profile、20保留（u32）；24 binding、32 token、40 PID、
48 TID、56 image_generation、64原RAX、72..112六参数，120 deadline_ns（均u64）。
参数按RDI/RSI/RDX/R10/R8/R9给出；event无可写恢复帧或内核指针。

结果：0成功；-1 unsupported、-2 shape、-3 address、-4 denied、-5 stale、
-6 state、-7 resources、-8 again、-9 timeout。正值仅bind ID/copy字节数。
旧基线`762a21e0`普通客体实测未知sys128返回-2；这属于旧原生invalid，
不解释为Linux errno。新SDK对任何失败query保持不可用，不靠-2区分版本。

第一片只接受普通building目标：不允许fork/exec构造体、线程配置、原生设备/服务权利。
controller与broker在活绑定期间不允许fork、exec替换或开启线程，返回state；
避免替换后身份继承或多线程并发copy。原生目标无法自行调用这些操作。
目标的内存访问限定当前原生低地址用户窗口内已驻留页；未映射/异步pager页返回address，
无隐式阻塞供页。写入需完整预检及COW准备，失败不产生部分数据写入。
受控进程的返回RIP必须是用户RX页，RSP须有可写用户栈；禁止恢复特权RFLAGS。

receive本身不阻塞、不无限等待，broker可用原生yield轮询。陷入发布时使用系统
monotonic_ns生成绝对deadline；到期目标以killed/-9终止并释放绑定，旧token为stale。
complete退出先失效token再走正常完成/回收链；普通控制者/代理退出、目标fault和
abort也清理绑定。绑定和请求序号全局单调，达到INT64_MAX拒绝新对象，不回绕。
闭包对资源配额及生命周期的资格仍以实现PR的真实客体为准。

## 当前实现边界

[受控共享页](mwh_shared_pages.md)通过 op31–34 在代理与目标之间建立受限别名。
内核维护绑定归属、权限上限和物理引用，文件语义在用户态实现。

x86-64固定最多4 CPU：每CPU初始化STAR/LSTAR/FMASK，LSTAR选择该CPU专用的
SYSCALL入口，以固定RIP相对偏移保存用户RSP并读取当前可信内核栈，构造现有IRET帧。
调度切换同步更新该CPU的TSS与SYSCALL内核栈槽；入口屏蔽可屏蔽中断，FS/GS不参与
可信栈寻址，NMI/DF使用每CPU IST。绑定后禁止给目标追加创建权或PIO。
陷入建立新的调度wait generation；代理complete通过目标owner CPU的有界唤醒队列
发布返回值与ready状态，队列满时保留该generation的一次性终态，不直接唤醒远程线程。
单线程目标的文本和栈须位于0x40000000..0x80000000内已有原生用户映射。
探针仅按链接脚本改址，SYSCALL指令和Linux调用约定不修改。普通4MiB静态ELF、
动态链接器和首线程TLS已由F12用户态消费者通过限定动态程序验证，见
[mwh_dynamic_profile](mwh_dynamic_profile.md)；clone/exec/信号与真实微信仍待后续扩展。
限定的单线程静态切片已在4 CPU主线镜像通过真实客体：返回、跨页复制、拒绝边界与
超时/退出回收，并观察到BSP和AP入口及远程owner唤醒；具体源码/镜像身份见
[整合记录](../work_log/d16d49c2_f24_f11_mainline_reconcile.md)。
完整COW、共享别名、pager及并发多目标组合未验，不从该限定运行推导这些资格。

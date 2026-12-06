# F11 · 通用执行域与陷入代理 v0.1

状态：claimed / contract_only。用于未修改Linux x86-64程序的通用机制设计；
内核不解释Linux syscall号码、文件格式或业务协议。实现、共享头和客体均待交付。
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
每代理最多8绑定、系统最多16绑定（首版规划值，内存成本须在实现时测量）。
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
不在长期等待中固定应用页；复制缓冲计入代理预算。业务I/O部分成功由代理返回字节数。

## ABI 认领与后续布局门

认领sys128 `sys_execution_domain`，仅claimed，不生成常量或可调用能力。
计划操作：query、bind、confirm、receive、copy、complete、revoke。
所有请求统一u32 version/size、u64 reserved头，精确尺寸、8字节对齐、保留位零。
请求和回复使用固定宽度字段；上下文快照必须单列x86_64 profile标签。
下一ABI细化PR须给出每个结构的字节偏移、尺寸、操作编号、错误数值、copy方向与
deadline形状、权限矩阵及旧内核行为；该细化合入后才编写dispatch/SDK。
本认领保留sys128用途，未给未定字段赋予运行含义。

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
第一切片完成前保留not_run；MSR设置日志不构成执行证据。

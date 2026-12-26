# F13-C1：受控上下文现场读取与恢复

状态：implemented / passed_subset；具体源码、系统与限定资格见
[运行回执](../reports/mwh_context_frames/README.md)。
依赖 [执行上下文](mwh_execution_contexts.md) 与 [字等待](mwh_context_waits.md)。

## 必要性与分层

event 仅导出 syscall 号与六参数，complete 仅写 RAX，context_prepare 仅允许
RSP/FS/RAX 三项初值。用户态无法保存全部寄存器/FPU，或进入处理函数后恢复原现场。
新增机制向认证 broker 导出明确的架构用户现场，并在完整预检后一次替换恢复。
内核只解释 x86-64 寄存器、映射权限与执行生命周期；Linux 信号、帧布局和策略
由用户态解释。原生 fork/exec 只作用于调用者自身，受控进程接口继续独立设计。

## ABI 与发现

认领 sys128 operations **21–23**。原 request96/event128 及所有旧查询的
长度/features 不变。新消费者只在独立查询成功后使用；旧内核拒绝新操作。

| op | 名称 | 输入 | 成功 |
|---|---|---|---|
| 21 | query_frames | 仅 action 非零；RSI 指向16字节对齐的 information_frames128 | 输出 v4，features31，返回0 |
| 22 | context_snapshot | binding/token；buffer 指向16字节对齐的 frame_state768，length768；RSI=0 | 复制完整现场，返回0，token继续有效 |
| 23 | context_restore | 同上，buffer为候选现场输入 | 原子替换并消费token，按owner/wait generation恢复，返回0 |

未列字段和 flags 必须零，RDX=0。query 输出前112字节沿 information_waits
字段顺序，base.version=4、base.size=128、features=31；offset112/116为u32
frame_state_bytes=768/fxsave_bytes=512，120/124为u32 mxcsr_mask/零保留。
新增 feature bit4。旧 query0/flags1、op11、op16分别保持 features1/3/7/15。

frame_state 为 little-endian、16字节对齐的明确 x86-64 profile，布局如下：

| 偏移 | 类型/字段 | 约束 |
|---:|---|---|
| 0/4/8 | u32 version,size；u64 reserved | 1、768、0 |
| 16/20 | u32 profile,flags | 1、0 |
| 24..56 | u64 binding,token,target_pid,target_tid,image_generation | 必须等于本次认证操作定位的实际身份 |
| 64..176 | u64 rax,rbx,rcx,rdx,rsi,rdi,rbp,r8,r9,r10,r11,r12,r13,r14,r15 | 用户通用寄存器 |
| 184/192/200/208 | u64 instruction,stack,rflags,thread_pointer | RIP、RSP、允许的RFLAGS、FS base |
| 216..248 | u64 reserved_tail[5] | 全零 |
| 256..767 | u8 fxsave[512] | 规范化 FXSAVE64；见下节 |

不暴露 CS/SS、vector/error、内核栈、内核地址或内部 thread_record 布局。
CS/SS始终由内核固定。现场身份是交叉检查，不赋予权限；恢复较早保存的用户
现场时，broker须填入当前delivery token及当前身份，其用户内容仍按本契约验证。

## 权限、预检与恢复

op22/23仅接受当前binding指定的活broker、匹配镜像代次和已delivery的有效token。
token精确定位一个被执行域捕获的blocked线程。controller、其他broker或原生
进程不能代用。snapshot失败不改输出/现场；restore先把完整候选复制至内核临时
对象并验证，再修改目标。错误保留token、现场、copy额度与原watchdog，允许重试。
现场操作独立于目标内存copy额度，不借此读写其他应用页。

恢复RIP须为本目标当前已驻留RX且非W用户页；RSP-8须完整可写，保持现有用户
窗口限制。RSP不额外要求16对齐，以支持真实函数/信号恢复位置。FS为0或按已有
TLS规则验证的低地址、16字节对齐、16字节驻留RW区域。通用寄存器可含任意用户
数据，不把值形似地址当访问授权。

RFLAGS允许掩码0x200cd5及固定0x202；固定bit1/IF须为1，其余未许可位须零。
IOPL/NT/VM/TF等拒绝，不将无效候选静默清洗成另一现场。snapshot按既有返回规则
规范化RFLAGS。FPU输入须通过下节检查，不能把不可信字节直接送入FXRSTOR。

完整预检后回滚由当前token构造但尚未start的reserved上下文，替换选定线程的
用户寄存器/FS/FPU，消费当前请求并通过原owner-CPU唤醒机制发布RAX与ready。
原token永久失效；迟到complete/restore不得覆盖新现场。已运行同伴的现场独立。
退出、超时、撤销及broker/controller死亡沿已有整域清理；无新的长期内核对象。

## FPU 字节与失败

使用当前 FXSR x86-64 profile，不导出XSAVE/AVX状态。规范化FXSAVE64只保留
FCW/FSW/FTW/FOP/FIP/FDP/MXCSR、8个80位x87数据、16个128位XMM；
byte5、FOP高5位、每个ST槽后6字节、416..511保留字节全零。
offset28的MXCSR_MASK采用本profile的架构保守值0xffbf；restore须与query一致，
MXCSR不得包含mask以外的位。可选DAZ bit6不在本profile中，避免不同CPU能力
引发内核FXRSTOR异常；若捕获现场已启用DAZ，snapshot返回unsupported且不写输出，
保持其真实原现场。将来扩展须采样所有可调度CPU的mask交集并单独版本化。
输入保留字段非零为shape。
内核临时FPU对象与实际恢复区均16字节对齐，避免FXRSTOR的对齐异常。

结果复用 execution_domain::result：shape为wire/保留位/不允许状态，address为
输入输出/目标RIP/RSP/FS权限，stale为token/身份失配，denied为主体错误。
资源预检失败真实返回resources，失败不提前发布。新增接口不改变旧complete的
失败/结束语义，也不捕获纯计算或已经park且无delivery token的线程。

## 验收与后续

host直接运行生产FPU/flags验证代码，包含MXCSR保留位及规范化边界；实际guest
覆盖完整寄存器/FS/x87/XMM快照与替换恢复、RX/栈/TLS拒绝、坏输出/输入后重试、
错误身份与旧token、reserved上下文回滚、独立线程/实例、退出与精确资源回收。
单核与四核分别绑定源码/系统/SDK，四核检查实际owner恢复；同进程并行仍后续。

后续用户态模块构造Linux signal frame、解释rt_sigreturn及mask/handler策略；
再独立扩展异步capture与park中断，最后验收取消/纯计算信号。受控fork须冻结
controller准入、真实parent/completion与FD继承；exec须原子换代与同伴撤销；wait
须认证亲子关系并单次领取。这些均不由现场往返结果推导完成。

回滚先停止使用本扩展的实例，再换匹配SDK/内核；旧查询/线程消费者保持独立资格。

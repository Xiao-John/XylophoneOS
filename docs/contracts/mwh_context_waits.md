# F13-B：受控上下文的原子字等待契约

状态：implemented / 私有驻留页通用机制；实现与限定证据见
[运行记录](../work_log/9ad81e72_mwh_context_wait_runtime.md)。基于F13-A真实上下文，
契约通过#633先行冻结，通用机制由#634交付。Linux线程消费者的独立实现与限定
资格见[线程profile](mwh_linux_threads.md)。
关联C01/C15/C20/C22/C23/C25/C29/C31、
[上下文契约](mwh_execution_contexts.md)及[线程等待契约](threading.md)。

## 必要性与分层

现有sys47/48只对调用进程自己的线程等待，无法由受认证的外部broker阻塞目标。
sys128 copy按字节传输，不能证明原子的32位futex比较/存储；保留delivered token
等待应用锁还受最多30秒陷入watchdog约束。无限yield轮询无法提供正确的比较入队、
丢唤醒防护和长等待生命周期。

扩充通用的32位字原子访问、比较后休眠/按地址唤醒及代理活动等待。Linux futex
命令/PRIVATE/clock标志、errno、clone、clear_child_tid、robust链表和退出策略由
用户态broker解释。内核不解析Linux结构，不遍历robust链表，不自动选择Linux返回码。
新增机制支持真实1:1上下文，复用进程生命周期锁、owner CPU唤醒、VM与TLB协议。

## ABI认领与旧行为

认领sys128 operations **16–20**；原request96/event128及op0–15保持。新操作未用
字段、request.flags（下表明确使用者除外）、RSI/RDX必须零。op16是独立扩展查询，
不得改写旧query0/flags1或op11严格SDK期待的features与输出长度。

| op | 名称 | 输入（除公共头/action） | 成功/失败 |
|---|---|---|---|
| 16 | query_waits | RSI指向112字节information_waits，其余零 | 输出v3/112，成功0；旧内核拒绝，新SDK据失败拒绝启用 |
| 17 | context_park | binding、delivered token、buffer指向64字节wait_seed、length=64 | 0表示原子登记等待并消费token；不匹配again、过期timeout、地址错误address；失败保留token/现场/原watchdog |
| 18 | context_wake | binding、当前delivered token、address、length为0..u32_max的唤醒数量 | 返回实际选中的等待者数，0也是真实结果；失败保留调用token |
| 19 | word_atomic | binding、当前delivered token、address、flags/value/length见下文 | 返回操作前的u32，范围0..4294967295；失败为原result负值 |
| 20 | wait_activity | binding、timeout_ns为绝对monotonic deadline（u64_max无限） | 有未delivery陷入立即0，否则阻塞broker；新陷入0、绑定撤销stale、到期timeout；唤醒后调用者重新receive |

op17–19只允许当前绑定指定的活broker、相同target镜像代次及有效token；op17/18
要求显式多上下文bind。op20要求指定broker及已confirmed活binding，token必须零，
controller不能代用。普通原生程序仅可query，不因查询取得目标访问权。

information_waits112：前96字节采用information_contexts字段布局；其base头为
version=3,size=112、features=15（旧bit0–2及新bit3=8）。offset96/100为u32
wait_seed_bytes=64 / waits_per_context=1，offset104为保留u64=0。其余容量与F13-A
查询一致，base.reserved、base.reserved_tail及contexts.reserved[2]继续零。
op11继续version2/size96/features7；旧query分别features1/3。

wait_seed64，8字节对齐，little-endian的x86-64 profile：

| 偏移 | 类型/名称 | 约束 |
|---:|---|---|
| 0/4/8 | u32 version / u32 size / u64 reserved | 1 / 64 / 0 |
| 16/24 | u64 address / u64 deadline_ns | 4字节对齐的目标地址；绝对系统单调时间，u64_max无限 |
| 32/36 | u32 expected / u32 flags | 期望值 / 0 |
| 40/48/56 | i64 wake_value / timeout_value / invalid_value | broker选择的三个不透明恢复值；内核不解释errno |

word_atomic flags：0=原子load（value=length=0）；1=原子exchange（value为u32，
length=0）；2=compare_exchange（value为新u32，length为expected u32）。未知flags、
高32位非零或多余字段为shape。CAS无论成功与否均返回旧值，由broker判断；不因
不匹配返回假写入成功。load需可读，写操作需可写；全部操作为单个32位原子访问，
采用顺序一致内存序。成功访问不消耗copy的字节额度，不包含跨页或字节copy替代。

## 比较、入队与唤醒线性化

F13-C8 的[受控字更新](mwh_word_updates.md)复用下述队列、映射身份和顺序。
它在比较交换成功后依次领取两个队列，旧 op18 的计数为零时仍不领取等待者。

等待地址限定当前低用户窗口已驻留的普通目标页；未驻留pager、设备、共享grant及
本阶段未支持的共享backing明确拒绝。对齐32位值不跨页；原子访问通过架构适配，
不在通用生命周期结构中混入x86指令或Linux数值。

park先完整复制seed、校验形状/内存/返回现场和可用wait generation，失败全不改变
目标；在同一生命周期/等待序列化区内以原子load比较expected并发布等待。waker的
存储发生在wake前；wake与park共享该序列化边界：先wake后park时比较必须观察
变化，先park后wake时必须找到已登记等待者。仅持锁读取字节不满足该要求。
CAS/原子访问也在同一已验证映射寿命中完成，不能验证后留出可复用页面窗口。

成功park回滚源token尚未发布的预留上下文，消费源token并保存现有寄存器/FPU/FS。
目标保持真正blocked，不运行用户代码。每上下文预留一个等待记录，等待期间不
申请完成队列资源；新建额度、wait序号耗尽、generation溢出须在消费token前拒绝。

wake以(binding、target image generation、虚拟地址及当前映射身份)匹配，按登记
先后选择至多length个等待者。被选中时原子领取该wait generation终态，再由owner
CPU发布wake_value；迟到wake/timeout不能覆盖已经决定的结果或唤醒复用的线程。
length=0不改变等待集合。调用wake的源token保持可供broker继续complete。

deadline到期领取同一单次终态并恢复timeout_value。只有wake/timeout/映射失效之一
可胜出；在调度安全点统一检查系统时间，不能另建futex私有时钟。纯写字而没有wake
不主动完成已经入队的等待，这与用户态锁的比较—发布—唤醒协议配合。

## 长等待、映射与撤销

成功park将执行域陷入watchdog转换为内核管理的字等待：原捕获token永久失效，
原30秒处理期限不继续杀死合法的长等待。等待有自己的绝对期限或无限哨兵；后续
被唤醒再次SYSCALL产生全新token与新watchdog。没有任意延长delivered请求期限的
接口，broker仍须在原期限内完成接收、验证及提交park。

长期等待不pin应用页。记录至少绑定进程/镜像/上下文身份及字所在映射；解除该页、
更换backing或改为不可读，必须在页退休/复用之前领取对应等待的失效终态，恢复
invalid_value。再次在同址映入相同内容也不能继承旧等待；其他页及仍可读保护转换
保持等待。VM操作仍在原TLB更新资格中预检，申请失败不得提前撤销等待或改变映射。
待扩展COW/pager/共享页时另行冻结实际对象键与生命周期，不从私有驻留页资格推导。

context_finish、整组complete_exit、revoke、目标fault/kill、controller/broker死亡
沿既有停止规则撤销等待记录；全组终态优先回收，不再恢复已终止应用。未发布的
等待不得泄漏内核栈/线程额度。broker死亡不能留下永远无人管理的parked上下文。

wait_activity先核未delivery事件与binding活性，再原子登记broker等待；新陷入发布
和绑定失效必须同时唤醒该登记，防止检查—休眠间丢通知。已经delivery的请求不使其
空转；操作不消费事件。deadline=0可作立即检查，有事件优先0，否则timeout。
坏binding/坏形状不改变原状态；等待输出无用户缓冲区，唤醒通过原生返回值完成。
一个broker一次等一个binding；多实例由独立broker管理，跨binding等待集后续另验。

## Linux消费者与验收门

用户态clone验证其支持的Linux标志及参数，先准备上下文、以原子word操作发布所需
TID、最后start。复制/发布失败按清晰事务边界回滚；不得先运行child再验证TLS/指针。
Linux exit先执行已支持的robust清理，再原子清零clear_child_tid并wake相应私有地址，
最后context_finish；exit_group继续选择整组终态。robust链表内容不可信，须有有界
遍历/长度/回环/指针验证及真实失败，不仅保存指针就返回支持。

FUTEX_WAIT/WAKE的Linux返回码映射由broker选seed返回值及翻译即时错误。clock、
bitset、requeue、PI、进程间共享futex及异步信号中断不在首个消费者资格内，实际
需要时继续实现并独立验收；不支持的请求明确失败。glibc是否降级及其错误路径须
实跑，不能用自有assembly的通过代替未修改pthread消费者。

交付拆分为通用机制、Linux线程消费者各自PR。必要验证包括：

1. wire/严格查询兼容、所有shape/主体/token/代次拒绝，原子load/exchange/CAS与负控。
2. 比较不匹配、wake先于park、park先于wake、多等待者有界唤醒、无等待者0、独立
   地址与实例隔离；跨核broker/target、资源触顶且其他实例继续。
3. 有限/已过期/无限等待；至少一次超过旧30秒上限仍存活，期间其他上下文/实例前进，
   随后真实wake恢复；broker等待须从调度观测证明阻塞，不以yield计数伪装。
4. unmap/remap同址、不可读保护与恢复、wake/timeout/关闭竞争、controller/broker死亡、
   整组kill、旧token及TID/generation重用拒绝；连续100轮后资源精确回到基线。
5. 自有Linux clone/TLS/clear_child_tid程序，再以锁定输入的未修改glibc pthread验证
   互斥/条件变量/join/线程返回与normal robust owner死亡，分别绑定实际源/SDK/镜像。

同进程同时在多个CPU运行仍依赖F24后续，基础等待实现必须为该并发边界设计；
4CPU online或当前group迁移不能成为同进程并行资格。完整信号/fork/exec继续F13-C。
回滚先停止使用本扩展的实例，再更换匹配内核/SDK；旧F11/F12/F13-A按各自profile回归。

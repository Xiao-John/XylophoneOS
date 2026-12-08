# F13-B 通用原子字等待实现

主agent独立负责本工作树的execution_domain共享头/SDK、通用等待状态、架构原子
访问及调度/VM退休接入、MWH定向客体。依赖#631真实上下文和#633先行契约。
复用已有稀疏树与单个外置构建，构建/客体串行，不增加容器。

状态：通用私有驻留页切片已实现，限定客体见下文。实现前已核对Discipline、state、宪法、ABI、
架构/受限C++/工具链/loader SDK及glibc相关约束。Linux解释与线程库留用户态。
后续将记录实际命令、源/产物身份、通过/失败、资源及未验边界。

## 已实现的机制

op16独立v3/112查询和64字节seed同步共享头/SDK/manifest，旧op11/features7与
原query/features1/3继续严格匹配。word_atomic通过架构代码对真实目标物理页执行
顺序一致u32 load/exchange/CAS，写操作另核可写权限；不把字节copy当作原子访问。

context_park在全局kernel gate保护的映射寿命和等待序列化区比较并登记，成功才消费源token、
回滚未发布上下文并建立新的wait generation。目标保持blocked，等待记录包含
映射物理页、地址、绝对期限、全局顺序及broker指定的三种不透明恢复值。wake有界
FIFO领取；超时/映射失效共用一次性claim，再走owner CPU唤醒。合法长等待没有
原陷入token，故不受旧请求watchdog误杀；再次SYSCALL产生全新token。

解除映射或保护为不可读只在VM变更成功后取消旧等待，在物理页释放/复用之前发布
invalid_value。未成功的VM预检保留等待；同址重映射不会继承旧等待。范围限低用户
窗口普通image/stack驻留页，当前受控构造没有fork/shared backing。共享/COW/pager
对象与PI/requeue/bitset/信号等仍须后续独立实现，不由本切片推导。

wait_activity原子检查未delivery事件后使指定broker真正阻塞，发布陷入、退休binding
和绝对期限分别给出0/stale/timeout。已delivery事件不导致空转；受控字等待无需单独
分配完成队列。原生MWH broker显式查询后使用该等待，旧内核查询失败保留既有路径。

当前全局kernel gate序列化内核机制；原子字访问另有真实原子指令及VM更新边界，
不依赖字节copy或“只有一个CPU”假定。调度器仍按process group在单CPU执行，
同进程同时跨核运行的调度资格继续F24，当前4CPU只作独立进程与迁移验证。

## 构建、失败与最终验证

最终执行源`6d0f6026`，系统build`d3b19911914b3088`；包含main `9ce8a109`。
本地QEMU11.1.2、GCC16.2.0、Binutils2.47.20260726；PR固定QEMU11.1.3另验。
正式公开的完整报告、原始串口、输入/工具/系统/SDK/ELF摘要见
[回执](../reports/mwh_context_waits/README.md)。执行全部串行：

```sh
python3 scripts/build.py --output-dir "$MWH_SYSTEM"
python3 tests/mwh_execution_domain_guest.py --system "$MWH_SYSTEM" --output "$MWH_WAIT_1" --cpus 1
python3 tests/mwh_execution_domain_guest.py --system "$MWH_SYSTEM" --output "$MWH_WAIT_4" --cpus 4 --integration
python3 tests/mwh_execution_domain_guest.py --system "$MWH_SYSTEM" --output "$MWH_WAIT_4_REPEAT" --cpus 4 --integration
python3 tests/mwh_dynamic_guest.py --system "$MWH_SYSTEM" --inputs "$MWH_INPUTS" --output "$MWH_DYNAMIC_1" --cpus 1
python3 tests/mwh_dynamic_guest.py --system "$MWH_SYSTEM" --inputs "$MWH_INPUTS" --output "$MWH_DYNAMIC_4" --cpus 4
```

五组通过：32、25、25、7、7项。三种100轮（旧执行域、双上下文、字等待）逐轮
检查，所有场景结束后free pages/tasks/completions精确回到各自基线。长等待先使
两个目标线程park，控制者另开独立执行域完成write/exit且资源回到等待期间基线；
35秒后同伴定时恢复再真实wake父线程。两名同字等待者由第三上下文逐次唤醒，
验证FIFO、有界数量和单次领取。原子u32最大值按正i64返回、只读写拒绝与CAS失败
保持内容也由实际客体检查。ASan/UBSan生产请求/等待claim与布局host通过。

首次`4fc48657`四核在word wake once失败；`f3b4d950`诊断候选四核在word wake
count失败，均封存报告/串口。它们未捕获当时返回数值，不把推断改称实测。
源码核对`tlb_rendezvous::begin_local`明确拒绝其他CPU的resident root，错误的
字操作VM租约因此不允许活远核同伴。修正只删除字操作的多余租约：页表查找、
原子访问与登记仍在同一kernel gate内，页退休也受同一gate序列化；实际映射操作
仍按原VM契约决定准入。新增被唤醒线程计算期间连续64次wake及返回值诊断后，
运行最终五组。未放宽既有返回值、资源或超时断言。更早绿CI只对应其旧候选。

本线稀疏树约47MiB，复用外置系统约99MiB（低于128MiB控制线），未增加工作树或
容器。其他两棵审查树保留；全局共4棵登记树的事实沿#631交接记录，不替他线清理。

## 剩余边界与下一模块

Linux futex命令/errno、clone标志/TCB、clear_child_tid和robust链表仍未接入本切片。
下一消费者用真实原子字操作发布/清零TID，以正式park/wake接pthread等待，并锁定
未修改glibc pthread输入。normal robust owner死亡、锁/条件变量/join各自实跑。
共享/PI/requeue/bitset、异步信号/fork/exec继续后续合同及模块，不能假成功。

已有F12页表变更使用local-only VM准入，活远核同伴持续运行时可能真实返回resources；
该路径的跨CPUVM更新须在接入完整Linux线程消费者时独立补齐与验收，不能把字操作
修复写成通用活线程映射已完成。128活线程、物理分配失败注入、共享/COW/pager组合、
同进程同时跨CPU执行、微信桌面/登录/持久化仍未验。MWH完整初版目标继续进行。

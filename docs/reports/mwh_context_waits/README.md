# F13-B 通用原子字等待客体回执

执行源`6d0f60260e8436231cf45cd57e3e4430317852d9`，基线含#631/#633；系统build
`d3b19911914b3088`。各JSON绑定源码、SDK、ISO、工具、夹具及ELF，所有serial保持
原字节。公开选择与原件摘要见provenance，平铺manifest索引全部叶文件。
本地QEMU11.1.2；固定11.1.3由PR CI另验。

- static_1通过32项：既有执行域/上下文回归、原子load/exchange/CAS及只读/形状/
  u32最大值边界、比较不匹配、过期与有限等待、wake先后、映射退休/同址复用、保护
  失效、代理/控制者死亡、两等待者有界唤醒，以及100轮字等待与精确回收。
- 35秒场景中，两目标上下文真正休眠，原生broker也阻塞等待；控制者另开一个独立
  执行域完成write/exit并回收，然后定时恢复的同伴实际唤醒另一线程。旧30秒陷入
  watchdog不会误杀已parked线程；这不表示任意delivered业务请求可以无限延长。
- static_4与static_4_repeat分别通过25项；两次均覆盖新等待/取消/多等待者矩阵。
  被唤醒线程执行计算期间，broker连续64次有界wake继续成功。真实activity_wait
  阻塞登记、陷入CPU及远程owner恢复信息在各JSON和原始串口中。
- dynamic_1/dynamic_4各7项：新原生broker使用显式发现的活动等待，原Ubuntu动态
  解释器/libc的true/echo/VM探针、拒绝与复用继续通过。全部场景恢复各自资源基线。
- 生产请求/等待claim及wire布局host检查通过ASan/UBSan。

首轮final_4在`word wake once`失败，补充诊断后的另一运行在`word wake count`失败，
两份报告/串口均保留。它们未记录实际负值，不能据此断言当时返回码。源码审查发现
字操作错误申请只允许本CPU驻留的VM变更租约，远核活动目标会被拒绝为resources。
修正移除字操作的无关租约，以kernel gate保护映射寿命和等待事务，仍用真实原子
指令访问数据；随后增加活同伴计算与连续wake并完成上述五组验收。早期一次绿CI
保留其自身提交范围，不能替代这个最终候选的独立CI。

本切片限定普通低地址image/stack驻留页。128活上下文、分配失败注入、全共享/
COW/pager组合、同进程同时跨核运行、完整Linux futex族/clone/robust/pthread、
信号/fork/exec及微信未由这些结果覆盖。活同伴持续运行时的页表变更准入仍须独立
推进；本组修复的是不修改映射的原子字操作。工作记录见
[实现与下一步](../../work_log/9ad81e72_mwh_context_wait_runtime.md)。

# F13-A 多上下文执行域：ABI先行认领

F12动态用户态消费者已能运行两个未修改Linux动态程序。继续F13前审查发现：
execution_binding持有唯一token/trapped槽，domain_call固定取main_thread(target)，
受控目标不能使用原生自进程线程构造机制。多线程会覆盖请求或恢复错误线程。

本组只认领sys128 operations11–15、独立v2查询与显式multi-context bind档，
不发布实现feature。完整结构、权限、错误/撤销、预算和验收见
contracts/mwh_execution_contexts.md。Linux clone/futex/信号策略保持用户态。

现有可复用对象：真实thread_record、单调TID、FPU快照、进程树额度、owner CPU
wait generation/唤醒队列和TLB更新协议。F06原生/GNU128线程资格不能替代受控
Linux线程资格；当前至少66线程观测用于容量目标，首个探针先验证2上下文隔离。

核对：ABI登记op0–10已分配，11–15无冲突；旧请求/输出尺寸保持；新文档链接
按Git对象核对，公开路径扫描通过。无代码变化，guest/线程消费者未运行。

下一独立实现PR：将请求状态从binding拆为逐线程预留slot，receive可处理其他未交付
事件；token反查具体线程；实现prepare/start/abort/finish与预算回滚，再运行单核和
四核生命周期客体。随后F13-B提供原子compare-and-park/wake并接Linux clone/futex，
F13-C交付进程/exec/信号。不得以文档合入宣称任何上述功能已实现。

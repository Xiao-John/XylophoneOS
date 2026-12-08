# F13-B 字等待与Linux线程消费者：先冻结通用契约

F13-A实际构造了独立1:1受控上下文。接续源检查确认sys47/48仅针对调用进程，
sys128 copy仍为字节传输，delivered请求watchdog最多30秒，MWH broker仍用yield
接收。直接以这些路径接Linux futex不能满足原子比较入队和无限等待。

本模块先认领sys128 op16–20：独立v3/112查询、64字节seed的context_park、
context_wake、32位load/exchange/CAS及wait_activity。旧op11查询保持features7，
新查询才报告bit3；当前只有文档，未导出feature、共享头或实现。

设计采用broker预先选择不透明恢复值，内核仅仲裁wake/timeout/映射失效并恢复
真实上下文。成功park消费原token且进入独立的内核等待生命周期，避免合法等待被
陷入watchdog终止。清零TID/robust链表/clone标志/errno均留在用户态。长期等待
不pin页，VM退休必须先取消旧映射的等待，防止同址复用串代。

权限、布局、线性化、时间、回收、失败原子性及必要客体矩阵见
[正式契约](../contracts/mwh_context_waits.md)。其中普通私有驻留页是首个交付范围；
后续共享/PI/requeue/信号仍按真实消费者需求扩展，不缩减MWH最终目标。

本组仅文档；未运行新的内核/guest/未修改pthread验证。提交前核对已分配op0–15
和新编号无冲突、检查链接及公开路径。继续复用现有MWH工作树与单一构建目录，
不创建容器。下一PR先实现原子等待及真正阻塞的broker，再接未修改glibc线程消费者。

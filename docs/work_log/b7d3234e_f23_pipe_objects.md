# b7d3234e · F23 全局 pipe 对象池（进行中）

## 认领与边界

本线独立处理全局 pipe 对象存储、容量及相应 SDK 清单、契约和验收，基于主线
`3a940c65`。使用现有 sys30–34、sys54 和 pipe token；不分配新的 syscall、mode、
wire 或应用特定内核 ABI。保持 sys34 v1 请求 144 字节、最多 16 项和每进程
16 个 native 引用。真实容量受系统对象、进程引用、树预算和物理页共同约束。

认领文件为 `src/kernel/arch/x86_64/tasks.cpp`、
`src/kernel/arch/x86_64/process_budget_tasks.inc`、
`src/shared/include/xos/process_abi.hpp`、pipe 范围的容量生成及审计脚本、
`docs/contracts/independent_pipe_transfer.md`、`docs/contracts/resource_capacity.md`、
`docs/contracts/abi_registry.md` 的 pipe 上限登记，以及对应 tests/fixtures。
不修改 `docs/state.md`；主协调者负责汇总正在进行的任务。与 GNU spawn 行为
文件不重叠；若需要修改共享构建脚本的同一区域则先向主协调者报告并协调。

目标是按需分配有界、地址稳定的对象，并验证跨进程并发、容量边界、失败
原子性、旧 transfer ABI、最后引用与进程树预算回收。当前尚未实施或验收。
独立源码树最多 128 MiB，宿主检查产物不超过 256 MiB；不使用容器，系统构建
和 guest 运行须与主协调者串行安排。未完成检查不标为通过。

## 当前实现与宿主检查

全局目录设为 64 个槽，单进程引用保持 16；对象由既有 `object_table` 按需
拥有，当前 `pipe_object` 包含 4096 字节缓冲与元数据，分配两个连续页。
最后引用关闭先唤醒等待者，再释放槽和元数据页；单调 token、原创建域计费、
继承和 transfer 路径保持。创建前完成全局和每进程容量、域预算及对象分配，
分配失败不发布 token、引用或输出。

`python3 tests/f23_pipe_objects_host.py` 及 `--sanitize` 用真实生产创建/释放
函数和对象表，替换进程、预算、copyout 与物理页接口，覆盖 64 个对象、16 引用、
模拟 OOM、未变输出与 token、别名保活和两页回收；不能代替真实内核或客体。
`python3 tests/resource_capacity_audit_test.py` 通过 8 项；单个内核 tasks 翻译
单元和 guest fixture 使用既有 SDK 交叉编译通过，尚未绑定最终系统或客体运行。
真实多进程满载、EOF/EPIPE、树预算、跨进程 transfer、阻塞 waiter 唤醒和
槽重用及 guest 回收测试已编写并完成交叉编译，未运行。等待者场景根据
无竞争时内核选择最低空槽的实现推断槽重用；guest 未直接读取内核槽索引。
对象页不计用户页树
预算；两页须连续，物理碎片也可能导致创建失败。旧内核仍为 8 槽，SDK
manifest 是构建声明而非运行时探测。

附加回归：`CC=x86_64-elf-gcc python3 tests/task_capacity_host.py --output
<XOS_HOST_OUTPUT>` 的任务、线程和完成记录等 12 项通过。初次用 macOS ARM
默认 `cc` 编译 x86 `int 0x80` 头失败，未得到报告；后改为 x86 交叉 C
编译器并重新运行全部检查。失败日志另存于本轮外置回执。上述宿主模拟结果
均不替代真实 guest。

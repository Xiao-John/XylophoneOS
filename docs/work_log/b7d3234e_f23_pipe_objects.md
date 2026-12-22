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

## 实际客体验收与回收

候选源码 `123785a84cc43f8a569e06891ad46ad4b9c712a1`（包含 GNU spawn 最终
候选）使用交叉 GCC/G++ 16.2.0、Binutils 2.47、NASM 3.02 构建普通 native
系统；2586 项系统源码逐项与 Git 提交的 blob 哈希比较。系统构建 ID
`9063c0e65e915b8d`，ISO SHA-256
`4ad370ac61c110c5eca671000c1440147207339dcff16b26b015372410d85ed9`，
系统 manifest SHA-256
`9692fd7d4055d6052d1193a9c37469cd9a09db2b13667bbbef677da5615e47a3`。
SDK manifest SHA-256
`88e2a3c2ff034d80071352b1d9a922ad31b33861c6973dbd838ba244312d18b6`。
本机 QEMU 11.1.2 TCG 使用 1 vCPU、512 MiB RAM 和 512 MiB 稀疏 FAT32 工作盘。

```sh
python3 scripts/build.py --output-dir "$XOS_SYSTEM"
python3 tests/f23_pipe_objects_guest.py --system "$XOS_SYSTEM" \
  --system-source "$XOS_SOURCE" --output "$XOS_GUEST_REPORT"
```

最终报告 `passed`：八个普通进程各持有 8 条 pipe，共占满 64 条；另一个进程
的创建被拒且输出不变。释放一个进程后另一个进程可反复创建和关闭。七个
持有者仍在线时，独立进程树的 1 条额度拒绝第二条；剩余别名保持计费，最后
引用关闭后额度返回。fork 的创建者退出后，孤儿进程仍持有原对象和原域账目，
最后关闭后账目归零。原生 transfer 的 invalid、readonly、pending、capacity、
loader 和 positive 六组均通过。等待线程确实阻塞，双端关闭并创建替代对象后，
旧 token 的读和等待被拒，替代对象可读写；槽位复用由本场景首空槽策略推断，
没有直接读取内核槽索引。EOF 与 EPIPE 均由真实 syscall 检查。

最终空闲页、任务、完成项回到 `(129550, 2, 0)`，IPC 与 Files 样本也回到
基线。[报告、串口、失败轮次和哈希清单](../reports/f23_pipe_objects_20261202/manifest.json)。
第一轮使用普通 spawn-file 导致 fork 构造权限拒绝；第二轮 quota 已通过但控制台
输出交错导致 runner 无法提取 PID，整轮记失败。修正后从新源码重新构建并
完整重跑；失败报告与原始串口保留。准备阶段的 archive path 错误及 zsh 路径
展开错误均未形成合格构建，也保留记录。

本次结果不代表 GNU pipe 完整组合、在途故障下所有 fork/exec、SMP 或 ECS
参考档整机压力资格。64 为本构建的硬界，不是单进程承诺；连续内核页碎片可
先导致分配失败。独占外置 case-sensitive APFS 临时卷上限 512 MiB，峰值约
248 MiB；逐项校验保全 313 个原始回执文件及完整 SDK 后卸载并回收卷，保留
回执约 25 MiB。本线源码工作树约 20 MiB，未使用容器。GNU spawn 已合并至 main `52cf7b50`；整合该实际 main 后再次验证 2586 项
系统源码及 20 项 guest runner/夹具源码均与上述客体验收绑定的字节一致。

# F06 首次 128 线程客体：保留的失败

状态：**失败**。原始输入为本地 `cae40ac2`，普通系统 build
`6d59108a35e13857`，显式 mode 2 supervisor 系统 build `8557d0c5a5ab48a5`。
本目录保存未改写的 runner report、manifest、QEMU 日志和串口。

实际 64 进程满额/回收回归通过；127 个高地址 TLS worker 与12个子进程已
同时运行，串口观察到18进程、145线程。最终资源恢复检查在
`process_thread_owned_counts_recovered` 失败，因此该运行不记通过，后续
guard-fault/128线程子进程cancel阶段未运行。

审计发现生产 `release_thread_range` 释放用户页后没有调用现有空页表裁剪
机制。早期 host 的模拟页分配与原32线程guest的owned-count检查未覆盖真实
页表页留存。新增真实PTE回归直接调用生产thread teardown，检查空PT/PD/PDPT
释放、共享上级表的活worker与image/anon映射、COW引用及guard ledger。

首轮runner在看见 `CAPACITY_FAIL` 前缀后关闭QEMU，串口未记录完整后缀数字；
保留该原始截断，不补造观察。后续runner先排空诊断，并在失败时输出可用页差。
新的修复与重跑结果单独绑定，不覆盖本失败记录。

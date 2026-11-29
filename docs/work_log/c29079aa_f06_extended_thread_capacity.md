# F06 显式 128 线程高地址 profile 与运行库容量一致性

## 范围

在 F05 容量查询基础上实现 sys52 mode 2，4–128 线程显式选择，保留 mode 0/1
原默认值、布局和低地址 arena。主线程仍在原位，worker 使用高地址独立 arena；
同步 native SDK、glibc 公共头与容量清单，扩大真实 pthread name/attribute、
online DTV retirement、sleep ticket 伴随目录。系统仍单 CPU，原有页与进程树
预算继续约束创建，不宣称 POSIX pthread_cancel 可用。

## 实现与验证

生产内核 host fixture 覆盖 128 条真实 owned thread records、满额失败输出
保持、TLS/stack/guard、配置冻结、旧 TID 拒绝和页/VMA 精确回收；真实页表
copyout fixture 验证显式高区、未映射 guard 和跨界拒绝。GNU name registry、
DTV reserve/cancel/retire/drain 和 sleep ticket 目录均实际填满 128 并复用。
普通与 ASan/UBSan 的可复核结果、源码哈希和边界见
[公开 host 证据](../reports/f06_extended_threads_host_20261129/README.md)。

客体入口为 `build_task_capacity_probe.py --thread-limit 128` 和
`tests/extended_threads_guest.py`。前者包括实际 guard fault、128 线程子进程
强制取消与精确回收；后者执行 128 pthread 的 join/detach/sleep interrupt，
同时回归旧 4 线程程序。首次实现提交的 host 证据不把待运行 guest 记为通过；目标
构建、运行与公开证据由整合流水线单独绑定。共享在线 GNU 128 线程 guest、
SMP、长期压力和实机尚未由本 host 记录覆盖。

## 真实客体暴露的空页表回收缺口

首次128线程客体实际达到18进程、145线程，但最终精确free-pages恢复失败；
[失败原串口](../reports/f06_native_first_attempt_20261129/README.md) 保留，未记通过。
生产 `release_thread_range` 先前释放user页，却把空的worker页表留到进程结束。
补充已有 `vm_prune_empty_page_tables_in` 调用，只释放全空owned用户页表。
真实PTE回归确认同上级表的活worker、image/anon映射、COW引用与guard ledger
均保持，最后worker退出回收PT/PD/PDPT。修复后的host证据见
[空页表回收记录](../reports/f06_thread_reclaim_host_20261129/README.md)，目标系统
须以新源码重建；GNU SDK只有实际inputs不变才可复用。

## 修复后真实客体资格

冻结生产提交 `0298e2b16f3f53494ca1dc788e98916e9af8e552` 后重新完整构建普通
系统build `8e9c2c6d63fbe97c` 与native专用系统build `e727bf3f3fbe1897`。
[native guest](../reports/f06_native_threads_20261129/README.md) 通过128线程、
实际guard page fault、128线程子进程forced cancel和所有owned资源/物理页
精确回收，并通过64进程满额与文件容量回归。

[GNU pthread guest](../reports/f06_pthread_threads_20261129/README.md) 通过
128线程join/detach/127同时sleep-ticket-interrupt三轮、两次重复，共762个
worker生命周期；所有TLS/TSD/name/stack/guard属性、EAGAIN原子性和旧TID
拒绝通过。旧四线程G3 suite与16轮detach回归通过，每次退出外部资源精确
回到基线。原GNU SDK实际inputs未变，manifest未改写；新系统与所有guest
产物在验收前后核对。初次失败不覆盖，目标资格不改绑到此后文档提交。

## 文档来源检查的后续完成

历史Git对象取得后，完整 `tests/docs_consistency.py` 已通过：本F06快照2571条
本地链接、79项ABI登记、73项历史来源；F05冻结分支的后续同入口检查也通过，
为2563条链接、79项ABI、73项历史来源。原F05报告保留当时尚未完成的状态，
仅在本新日志补充后续事实。原始JSON检查输出保存于本次native证据目录，
文件为 `docs_current_report.json` 与 `f05_docs_later_report.json`。
原串口CRLF及末尾shell prompt空格逐字保留，Git属性仅在三个F06原日志目录
声明这些既有字节的whitespace语义，源码/其他文档仍按正常规则检查。

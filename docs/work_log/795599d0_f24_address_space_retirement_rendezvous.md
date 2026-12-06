# F24 address space retirement rendezvous

2026-12-06 · 基线 `de86f25`（PR #561）· 分支 `codex/f24-tlb-rendezvous`。
本 PR 以 `codex/f24-scheduler-foundation` 为 base，独立交付整地址空间退役。

## 已完成行为与取舍

实际 `create_address_space` 将每个 user CR3 注册到有界 registry，分配非复用身份。
registry 容量与 `XOS_PROCESS_CAPACITY` 同步；容量或身份耗尽时释放未发布的三个
页表页并返回真实创建失败，不留下空成功对象。根页物理地址再次使用也获得新身份。

实际 scheduler/exec 的 `load_address_space` 通过 registry 执行 CR3 切换，先完成
真实硬件写入及旧 user context 失效，再更新 CPU residency。这个 profile 未开启
PCID，user 页未标 global。若 future adapter 使用 PCID、global user page 或多个
CPU，必须提供等价的失效证明，不能继续借用本次 BSP 结论。

整空间 retirement 捕获身份、generation、目标 CPU mask 和原始绝对单调期限，
禁止新进入。仅真实 switch/flush 或匹配 CPU incarnation 的独立 offline 证明
能够移除目标；过期请求、旧 root 身份、错误 CPU incarnation 或仍在该空间的
CPU ACK 均拒绝。队列/registry 的 acquire/release try-lock 不等待 IPC 或设备。
CPU re-online/hotplug 不支持；单纯 IPI 超时不能伪造 offline。

`destroy_task` 在任何资源 teardown 前调用 retire gate；未齐 ACK 或期限已过时，
保留 process、所有线程、CR3、页表、backing 和额度，设置 `reap_pending` 后返回。
后续 reap 保持原始 deadline，超时的 registry entry 进入 quarantine，迟到的
真实 flush/停机证明允许后续清理完成。`destroy_address_space` 只有成功 claim 后
才释放实际页和表，最后 retire 身份；不能重复 claim 或 finish。

选择整空间销毁作为本模块边界，是因为逐页 unmap/protect、COW publish、批量
释放、table prune 分布在不同事务中，直接全部改造会掺入未完成的跨核 VM 事务。
本模块已实际接入生产路径，逐页多核 shootdown 保留为下一独立模块。

## destroy 调用方核对

| 调用方 | 身份/失败处理 |
|---|---|
| `destroy_task` | 原始 process/CR3 在 gate 前完整保留；未完成时返回并重试，未清线程、页或额度；测试注入拒绝验证此路径。 |
| `prepare_task` 的两条构造失败回滚 | 新 root 从未进入 CPU，立即 retire；保持原先释放 metadata 的顺序。 |
| `core/self_check.cpp` 与 `cow1_self_check.cpp` | 检查用 root 从未切入，立即 retire；结果仍只属于对应 self-check/host 范围。 |
| `destroy_address_space` 直接调用 | 无效参数仍返回 0；对已知 root 的不安全直接销毁是 kernel invariant failure，不能返回“回收成功”后丢失唯一引用。 |

公共 ABI、SDK、syscall 编号不变。新增声明只在 kernel 私有 `memory.hpp`；无需新
用户机制或 newlib 依赖。`state.md`、共享路线表与旧冻结证据保持由对应维护者处理。

## 实际验证

工具：Debian g++ 14.2.0、C++20；构建输出外置，约 12 MiB。
命令中的 `f24_tlb_out` 表示本次外置输出位置，从仓库根运行：

```sh
f24_tlb_out=../build_f24_tlb
python3 tests/tlb_rendezvous_host.py --sanitize --output "$f24_tlb_out/retirement"
python3 tests/task_capacity_host.py --output "$f24_tlb_out/caller"
python3 tests/cow_runtime_host_test.py
python3 tests/kernel_runtime_compile.py --output-dir "$f24_tlb_out/kernel_compile"
```

- **PASS，4 组，UBSan**：新 fixture 编译真实 paging、allocator 和 registry，只替换
  CR3/TLB 指令及 host direct-map；验证真实 load/depart/销毁次序、retiring root
  准入拒绝、pending/timeout 保留实际页和内容、失败 flush 不 ACK、迟到 flush
  清理、物理 root 地址复用拒绝旧身份、错误 incarnation 拒绝、可信 offline 收尾、
  有界 admission 与 exactly-once claim/finish。最终实际分配/引用均回到基线。
- **PASS，13 组**：已有生产 allocation/reap fixture 增加退役 gate 拒绝场景，核对
  process、线程、CR3、分配页数与 `task_total` 全部保持；恢复 gate 后可清理至零。
  原容量/回收场景同时通过。首次提取编译发现缺少 `mark_reap`，已将该真实函数
  加入提取列表后重跑通过；不以测试 stub 替代该行为。
- **PASS，8 组**：已有真实 COW/page backend 宿主回归覆盖 copyout 回滚、权限、
  页引用、三代 fork 和最终清理，原单 CPU 行为保持。
- **PASS，7 个对象检查**：default/eager/vm1/cow1 的 tasks，加 paging、cpu_time、
  exceptions；使用既有严格标志和 declaration-only generated headers。
- **NOT_RUN**：链接/boot、1/2/4-vCPU guest、硬件 IPI、实际 AP/offline、逐页多核
  unmap/protect、SMP 混跑和尾延迟。没有据宿主用例宣称 F24 或 SMP 已完成。

临时证据为外置 `retirement/host.log`、`caller/report.json` 与
`kernel_compile/compile.json`。持久结论及关键输入保留如下：

| 源文件 | SHA-256 |
|---|---|
| `src/kernel/core/tlb_rendezvous.hpp` | `0c1093fca2db735fbac690f07649fd1729f73963fd3fcf2380b815b3170eae8c` |
| `src/kernel/arch/x86_64/paging.cpp` | `ac51d8f6e3c55287e9d263e00d55d9740ccd0cb221e87b4f00bdcfc3b43e4127` |
| `src/kernel/arch/x86_64/tasks.cpp` | `3419f665a0906659dc04672876667b0111510859e1ede5e1c6e8f7e5c297a9bb` |
| `src/kernel/include/xos/memory.hpp` | `0296b6de36a8e1001bb63014754ec89fc8c81f4f5cbab05d2819975150e611db` |
| `tests/tlb_rendezvous_host.py` | `3b7ebe52bb85ff93f7166ff1b9523ad1df4e67de1eaa505e70c7e552994ccf05` |
| `tests/tlb_rendezvous_host_test.cpp` | `0571f29d425f6b248e553e21624d9da8f030cd15694944fc4117fdadf6eecc75` |
| `tests/task_capacity_host.cpp` | `696d913722478ef0d3d1e6b813651882dba5be02a3f85517d0341a02322f74ef` |
| `tests/task_capacity_host.py` | `4201af0c71d2b8f6be1dd74df5f5b912922c5d0e7b8405e4038988471e37d43c` |

## 下一模块

接通页级 invalidation/permission reduction 的 generation、TLB ACK 与 backing
释放事务，覆盖 COW、批量解除映射和空表回收；再实现可信 AP/current-CPU/IPI
adapter 和退出/迁移锁顺序。registry 的元数据锁不替代对象表、页表和进程生命周期
的并发保护，现阶段禁止凭本模块开启多个 CPU。

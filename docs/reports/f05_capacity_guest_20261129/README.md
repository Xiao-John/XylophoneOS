# F05：运行内核容量与满额进程生命周期客体证据

状态：**通过**。这是 QEMU TCG、单 CPU、512 MiB 上的真实 XOS guest；不包括
物理硬件或 SMP 资格。生产输入为本地 `e02f0803e778680d545b90d91b17c278571e5357`，
树与实际构建命令见 `build_binding.json`。原始 runner report、串口、QEMU 日志和
验收 manifest 原样保存；新增顶层 `manifest.json` 统一绑定此平面目录。

## 实际结果

| 验收项 | 观察 |
| --- | --- |
| 普通系统和匹配 native SDK | 构建通过；基线 build `f1a86ea0e71f918b` |
| 显式 supervisor 系统 | 构建通过；被测 build `011fddd20d76ca60` |
| 声明进程上限 | 运行内核查询返回 64，实际创建 58 个同时运行子进程，加已有 6 个达到 64 |
| 满额准入 | 连续三次额外 create 被拒绝，任务、完成记录、可用页保持不变 |
| 身份与回收 | 取消并 wait 后槽可复用，新 PID 更大；旧 PID cancel/abort/wait 均拒绝；全部退出后精确回到基线 |
| 既有线程组合回归 | 12 个并行子进程 + 每进程 32 线程；实际共 18 进程、49 线程 |
| 文件容量回归 | 48 个不同文件并发打开，最高 FD 255，耗尽/复用/CLOEXEC/共享 offset；离线核对 48 文件的真实字节 |
| 最终清理 | 回到 6 进程、6 线程，reserved=0、results=0；supervisor 退出并回收 |

runner 在启动前与结束后核对系统源码、产物、SDK 和 supervisor binding；唯一
允许的 fault 是既有 pid 5 启动边界探针。串口包含唯一 `CAPACITY_ALL_PASS`。

`guest_manifest.json` 是未改写的原始 runner manifest。`report.json` 内
`capacity_profile.guest_qualification=not_run` 是 **构建时** SDK 能力清单中的
原值，未被回填；该运行的独立结论由同文件顶层 `status=passed`、实际观察和
源码/产物双端核对给出。公开 API 合并提交与本地生产树的映射由整合记录保留，
不把该证据悄悄改绑到未来代码。

host 证据见 [F05 host](../f05_capacity_host_20261129/README.md)。扩大的 GNU
pthread guest、SMP、长时压力和物理硬件未由本次覆盖。文档链接 2562 项与 ABI
登记 79 项独立检查通过；完整历史来源 gate 因需拉取历史 Git 对象未完成，
不作为本次通过项。

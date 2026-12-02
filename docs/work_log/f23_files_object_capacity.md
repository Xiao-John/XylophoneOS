# F23 Files 对象容量独立档认领（2026-12-02）

状态：claimed；基线 fb96bbfb6aae356290a074d9cf5b886b7020f8be。目标是使现有全局 Files file object 与 FatFs lock 容量可独立配置；默认 256，显式验收 FD256 / Files session handles288 / objects512。沿用已有 `XOS_FILE_OBJECT_CAPACITY`、`FF_FS_LOCK`、manifest 的 `file_objects_system`、Files wire、错误与权限，不认领 syscall、operation、wire 字段或内核 ABI。省略新选项时保留所有既有默认与 FD 档派生行为。容量是服务上限，不承诺在全局内存、句柄、描述或磁盘资源不足时成功。现有 ECS 基准不是已观察到此池耗尽的证据。

认领：`scripts/resource_capacity_manifest.py`，系统与 SDK builder 的资源参数传递、动态双 SDK 资源匹配，相关 Files/SDK 定向测试及资源契约；在 `docs/contracts/abi_registry.md` 追加本条独立配置登记。不修改 `docs/state.md`；不占用 IPC kernel、IPC SDK 或 IPC action；与 F23 IPC handle profile 线独立。变更前通过协作消息告知 IPC 线；共享契约仅追加独立条目，集成时逐项复核。

验收计划：默认及旧 profile 字节不变；显式 512 并检验 native / GNU SDK manifest 与生成头、动态组合不匹配拒绝；生产 Files/FatFs 定向测试覆盖跨 PID 全局占满、共享 inode、关闭及进程退出回收、容量拒绝不截断现有文件。真实系统构建和 guest 前协调独占窗口，源码、构建、结果及限制留可核验记录。

## 验证结果（2026-12-02）

源码候选 `730a8051fe7a07e5294218e31579b57d30402d9b` 已合入 IPC 线 main e8007e21，构建和客体前后 2,587 项源码绑定一致。目标 profile 的真实 guest clean、exit、launch 三场景通过，运行服务报告全局对象512；该 guest 没有填满对象表。真实 Files/FatFs 宿主场景在默认256和目标512配置完成多 PID 对象触顶、共享 inode、满额 O_TRUNC 无损及释放回收；FD32 打开描述限制先到，饱和子场景跳过。原始报告和可公开脱敏证据分别留存，见 `docs/reports/f23_files_objects_20261202/`。大小写敏感 512 MiB 限额卷原始文件逐项校验归档后已卸载回收。

独立审阅发现首次 SDK staging 报告绑定了 #520 之前的 IPC 共享头，因此已在整合后候选 `a22e65c9` 重跑 64 项宿主 staging 检查，逐项核验其源码哈希并替换公开报告；新 128 MiB 限额卷的 267 个产物逐项核验归档后已回收。该补测仅影响报告，系统候选与最终 head 的源码绑定仍需复核。

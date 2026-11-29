# F09 Files block backend and user-space modern Virtio storage

> 下述原记录保留组件阶段的源码、测试和待办语境；最终整合结果见本文末尾及[整合验收](4fa47c5e_foundation_integration_acceptance.md)。

编号 `f03281e5`，由本标题按 `scripts/work_log_id.py` 生成。2026-11-29。
状态：实现完成，组件宿主验证通过；真实 guest 由 foundation 整合流程串行执行，
本记录的组件阶段不把未运行客体写成通过。未修改 `docs/state.md`，由整合线归并。

## 问题与实现

原 FatFs、私有持久槽、维护同步和块基准各自直接调用 ATA 系统调用，不能选择
独立用户态块驱动。F09 将这些入口统一到 `block_backend.hpp`；默认 ATA 兼容保留，
显式构建选择现代 Virtio，没有失败回退至其他介质。私有槽布局的容量限制改为
实际 FAT32 BPB_TotSec32 上界，不再使用 ATA LBA28 上限定义后端无关布局。

用户态 `virtio_block` 完成 PCI capability 发现、VERSION_1/FLUSH 特性协商、
FEATURES_OK 回读、8 项 split queue、单一在途请求、IN/OUT/FLUSH、RO、容量及范围
校验。used index/ID/length/status 在拷贝与回收前全部检查，读错误不发布 DMA 内容。
默认请求期限 5 秒，复位期限 1 秒，均为单调绝对期限。提交后超时返回 UNKNOWN，
reset 后 close；停止失败复用内核 DMA quarantine，没有提前释放活跃 DMA。

新增 sys112 operation 12 的 C20 论证和兼容登记见
[设备契约](../contracts/device_authorization_v1.md#10-f09-初始-files-的封存设备认领)。
只允许内核初始 Files PID/角色认领构建封存的设备，零输入、固定 QUERY/MMIO/DMA
权利；不是以名称、自报 PID 或请求参数授权。新内核代码只扩展通用授权、BAR 过滤
与 reset observer；所有设备协议和队列位于用户态，遵守 C28。默认 ATA 的存量
内核驱动仍待既有整改线迁移。

精确设备范围与 OASIS Virtio 1.2 主规范引用见[块后端契约](../contracts/block_backend.md)。
支持 `1af4:1042` 与具有现代 capabilities 的 `1af4:1001`；不声称 legacy I/O transport、
NVMe、任意 ECS、IOMMU、热插拔或 SMP。轮询 grant 关闭未绑定 PCI INTx。

## 组件阶段实际验证

| 验证 | 实际结果 |
|---|---|
| `tests/virtio_block_host.py --sanitize` | ASan/UBSan 通过；生产 driver + block_backend + FatFs 适配器，共 1,843,077 主模式断言；65536 次队列索引回绕，13 个协商/配置场景，9 类完成/状态故障，2 个超时/复位组合 |
| 同 runner RO / missing 模式 | 分别 239 / 9 个断言；STA_PROTECT、禁止提交写入、真实 FLUSH、设备缺失不回退 |
| `tests/fatfs_diskio_cases.py` | 原 ATA 路径 10 项通过，含 32 位边界与 64 位扇区累计 |
| `tests/file_semantics.py` | Files + 真实宿主 FatFs，26 项通过 |
| `tests/ipc_device_host.py` | 真实设备 store/allocator 8 场景通过 |
| PCI observer fixture | 生产 `pci.cpp` 通过；现代/过渡块 ID、RAM overlap 拒绝、INTx 屏蔽、reset 状态和映射更新；临时 include 使用 F01 `4663c180` 的 memory.hpp 以验证新接口依赖 |
| 新驱动/原生适配器/块后端 | 用仓库 COMMON_FLAGS/X86_FLAGS（含 Werror/Wconversion/Wshadow）宿主 C++ 编译通过 |
| 构建与 runner Python | py_compile 通过 |
| SDK 全量构建与真实 QEMU | 本组件阶段 `not_run`，留给 foundation 整合串行执行 |

ASan/UBSan 是本次宿主检查；fixture 没有堆分配，executor 的 ptrace 环境不能运行
LeakSanitizer，因此仅关闭 LSan，未把它记为通过。生产 PCI 测试替代硬件 PIO/页表边界，
不会证明真实 PCI 事务、调度或 DMA 硬件隔离。

## 真实 guest 交付与集成依赖

`tests/virtio_block_guest.py` 和 `tests/fixtures/ipc_device/block_backend_guest.cpp`
提供可直接运行的客体资格路径：新建临时 FAT 镜像，guest 通过 Files 写/sync/read
8193 字节，新 QEMU 进程冷启动逐字节读回，host 离线 export 再核对；普通执行进程
同时验证 operation 12 的拒绝与结构检查。Virtio 模式只挂 Virtio 工作盘，ISO 使用
构建的 `xos-install.iso`。同一 Virtio system 可以分别跑现代和 transitional-modern；
ATA 用独立默认构建运行同一 fixture。完整命令见块后端契约。

依赖 F01 的 `physical_range_overlaps_ram`，以及 F07 的 `reserve_device_vma` /
`release_device_vma`。device_tasks.inc 在所有 MMIO/DMA 映射前预留 VMA，映射失败
回滚，解除映射后释放。CPU DMA 指针用授权 VA，不直接解引用设备物理地址。
build.py/user_build.py 只添加局部选项、封存宏、manifest 与 Files 链接对象，便于和
boot/memory/capacity 分支整合。没有远端写入或 PR 合并动作。


## 2026-11-29 整合验收完成

真实 Virtio 固件交接故障已按两阶段 reset/DMA 门禁修正，保留原失败和 PCI/queue
诊断。最终源码的 ATA、modern 和 transitional-modern 各通过 3 项：写/sync、
新 QEMU 进程冷启动读回、离线逐字节核对 8193 字节；普通进程不能认领封存的
Files 启动设备。物理云主机、NVMe、legacy I/O-port transport 与任意早期 DMA
退役保证仍未纳入本轮资格。

最终运行源码为 `86537d8c9555dd1901fe2ca9056b9a2d1106696a`。镜像身份、公开证据、
宿主范围、失败记录和重现命令统一见[整合验收](4fa47c5e_foundation_integration_acceptance.md)。

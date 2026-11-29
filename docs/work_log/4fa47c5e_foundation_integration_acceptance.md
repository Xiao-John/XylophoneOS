# 4fa47c5e F01–F09 底层扩充整合验收

## 范围、基线与交付

本轮通过 [PR #469](https://github.com/Xiao-John/XylophoneOS/pull/469) 汇总 F01–F09。
基线为 `8165dce04fdf425566a6100fbd8fc2df49624188`。内核元数据页、VMA 所有权、
任务对象、SDK 和 Files 后端相互依赖，作为一个跨层基础能力里程碑交付。
最终运行源码身份为 **86537d8c9555dd1901fe2ca9056b9a2d1106696a**；后续文档和派生证据提交不改变这些源输入。

恢复环境时旧临时 Git 对象库已经丢失，保留源码从上述 main 重新核对后以 c3e29618
公开保存，未伪造丢失的旧提交对象。后续修订逐提交保留在本 PR。

| 项目 | 本轮实际机制 | 仍然明确的预算或边界 |
|---|---|---|
| F01 | 消费规范化固件 RAM banks，按稠密 bank 索引管理 bitmap/refcount；保留内核、载荷和元数据；高半区 supervisor/NX direct map | 当前物理地址预算 64 GiB，并与 CPU 地址宽度取交集；实际高内存客体见下表 |
| F02 | 按实际 PT_LOAD 与 kernel_end 装载、生成映射；载荷从可用 RAM 选择连续区间 | 内核仍是 1 MiB ET_EXEC；没有 kernel KASLR/ET_DYN 或 UEFI 资格 |
| F03 | 宿主镜像生成有界分块复制，用户态向 Files 流式安装；格式、容量、溢出均预检 | BIOS 载荷仍整体保留在 RAM；没有光盘按需分页装载 |
| F04 | 内存、内置模块与文件共用静态 ELF reader，取消该路径的整镜像 128 KiB 缓冲及准入限制 | 动态闭包 bootstrap 与 dynamic-run 控制器仍有独立 128 KiB 预算；ELF、VMA、内存及文件服务预算继续生效 |
| F05 | 按需拥有页的稳定进程对象和伴随事务表；耗尽、回滚与回收可验证 | 默认 64 进程，进程树权限/预算继续独立生效 |
| F06 | 动态线程/完成记录对象表，与每进程 arena 分离 | 默认全局 256；legacy 每进程 4，显式配置可选 4–32；单核 |
| F07 | image/heap/TLS/stack/guard/anonymous/grant/device/DMA 统一 VMA 所有权与事务生命周期 | 兼容现有地址窗口；匿名 256 片段、其他映射 512 记录，总目录 768；未提供 ASLR/SMP |
| F08 | native/glibc FD 及本地对象按稳定块增长，预留失败先于远端副作用 | 默认 256 FD；Files 会话/description/inode 和进程树预算不是无限资源 |
| F09 | Files 独立块后端，ATA 与用户态 Virtio modern split queue；受限启动认领与 DMA 生命周期 | 实验资格是 QEMU BIOS、现代及 transitional-modern；不声称物理云主机/NVMe/IOMMU/热插拔 |

对应契约：[物理内存](../contracts/physical_memory.md)、[流式引导](../contracts/boot_streaming.md)、
[资源容量](../contracts/resource_capacity.md)、[VMA](../contracts/virtual_memory_areas.md)、
[块后端](../contracts/block_backend.md)。

## 接口和兼容

sys52 mode 0 保留旧的 4 线程行为；mode 1 以 24 字节请求显式选择线程预算，首次
成功 worker 预留后不能再改变。sys112 operation 12 只允许构建封存的初始 Files
身份认领指定块设备，调用者不能选择 PCI instance 或自行声明角色。原 operation
1–11 布局保持。共享头、SDK、ABI 登记与专项契约随实现同步。

原基线已经登记 sys88 action 24，却缺少 holder-local release 的内核实现；本轮补齐
实际 dispatch、pin/continuation/owner preflight 和计费生命周期。旧 feature 查询
flags 0/1 返回 `0x1f`，flags 2/3 才选择 `0x3f`，没有把旧查询自动升级。

## 审核中修复的实质问题

匿名 continuation 进入 publishing 后，退出清理必须先取消或排空事务，再撤销可能
共享页表分支的 grant；否则 grant teardown 会 prune 尚待发布页面所依赖的页表。
VMA 事务只发布本次匿名记录，与存活的其他 owner 合并，不能从旧快照复活已撤销的
设备映射。该修复先由真实 allocator/PTE host fixture 复现，再补实际客体生命周期。

sys9 改为两遍计算/准备整段输出、逐行复制，内核栈不容纳整个任务列表。短缓冲、
不可写尾页及 COW OOM 均不返回部分列表。native OPEN 在发送可能 O_TRUNC 的远端
请求之前预留本地 FD/object，FD 已满时不改变文件。离线 FatFs helper 同步绑定
新容量头，避免 SDK/宿主缓存沿用缺失依赖的旧构建。

真实 Virtio guest 首次因固件保留 BME/status 15 而无法认领设备。修复仅在封存的
bootstrap 路径先占用 pending 记录、暂停 BME；用户驱动复位后，首次 DMA 启用必须
实际读到 status 0。检查/映射/读回失败和未复位关闭保留隔离记录，普通 GRANT
不能绕过。具体时序和保留内存证明见 [接管记录](0dc058db_virtio_bootstrap_handoff.md)。

验收入口也保留了真实修订过程：installer 临时协议清单须留在项目中；Virtio 专用
callback 定义须随配置条件编译；容量程序需显式选择 POSIX 2008 接口；初始主管
没有普通 loader startup，容量 fixture 因而使用 raw CRT 和显式 libc 初始化。
本地 startup-v1 只描述既有 stdio，不伪造 approved roots 或 Files 权限。原串口只
直接观察到 PID 7 提前回收；退出 127 来自已核实的 CRT 空 startup 分支分析，不能
说成串口打印的值。runner 增加提前回收/故障即失败，原容量门槛全部保留。

raw CRT 链接成功后还暴露了 receipt 角色误用：容量 producer 曾调用 terminal
专用 startup-v3 校验。修订把有界 ELF 布局提取与角色约束分开；terminal 保留
唯一合法 V3 marker，capacity 明确拒绝任何 `.xos.exec` 节。两份既有实际 ELF
交叉验证四项通过，原 ELF 字节未变，terminal 布局与原 receipt 完全相同。

grant runner 的首次新源码实跑停在准备阶段：没有自动启动的 Net 服务返回
`net: no owned service`，旧脚本却等待退出码。修订准备检查，仅接受完整且互斥的
“没有所属服务”或实际正常退出结果；非零退出、故障、控制错误及超时仍失败。
grant 用例、权限断言与每次操作后的精确资源余额检查保留。

## 最终实际验收

| 验收 profile | 实际结果 | system build | 公开证据 |
|---|---|---|---|
| 分段引导与流式安装 | 15 项通过；20 MiB 内核探针、40 MiB + 333 字节载荷、超过 128 KiB 的静态 ELF、BSS、RO/NX、畸形拒绝与 2 MiB/s 慢速介质 | `cc450929958930c8` | [boot](../reports/foundation_boot_final_20261129/README.md) |
| 高内存与显示 | 1G/5G 均通过；两者实际分配到 512 MiB 以上，5G 还分配到 4 GiB；每组 23 项显示检查、1,920,000 字节 framebuffer 精确核验及资源恢复 | `cc450929958930c8` | [memory](../reports/foundation_memory_final_20261129/README.md) |
| 进程、线程、FD | 18 个并发进程、49 个线程；单进程 32 线程、12 子进程；48 独立文件、FD255、耗尽无截断、别名/标志/复用；恢复为 6 进程/6 线程，reserved/results 为 0 | `12f5f0b712e06c3c` | [capacity](../reports/foundation_capacity_final_20261129/README.md) |
| holder-local grant release | 9 类用例 × 3 轮，共 27 次；每次及最终 free/tasks/completions 均恢复 `(124392, 2, 0)` | `cc450929958930c8` | [grant](../reports/foundation_grant_final_20261129/README.md) |
| VM2 | 默认 9 项：4 TiB sparse/fragment、6 类真实保护 fault、staging/publishing 两阶段 kill 与回收 | `8e7905d80ae16ac1` | [VM2](../reports/foundation_vm2_final_20261129/README.md) |
| VM3 | 3 项：两轮 fork OOM/隔离/exec 和大 fork 取消；基线与恢复均为 `(129467, 4, 1)` | `8e7905d80ae16ac1` | [VM3](../reports/foundation_vm3_final_20261129/README.md) |
| ATA | 写/sync、独立 QEMU 冷启动读回、离线精确 8193 字节，3 项通过；普通进程启动认领被拒绝 | `cc450929958930c8` | [ATA](../reports/foundation_ata_final_20261129/README.md) |
| Virtio modern | 同一 8193 字节三阶段持久化和普通进程拒绝检查全部通过 | `a665f1b41b6697b2` | [modern](../reports/foundation_virtio_final_20261129/README.md) |
| transitional-modern | 使用现代 capabilities 传输，同一三阶段持久化和普通进程拒绝检查全部通过 | `a665f1b41b6697b2` | [transitional](../reports/foundation_transitional_final_20261129/README.md) |

[宿主证据包](../reports/foundation_host_final_20261129/README.md) 汇总 22 组记录，区分当前输入、
窄范围等价、保留的历史结果及失败；这不是把 22 组全部计作新的 guest 通过。
最终冻结系统完整匹配 2,444 项源码输入。原始记录中的未匹配声明、条件编译等价、
缺失输入绑定及尚未执行项继续可见。VM2 没有运行长 sweep/icount；VM3 没有覆盖独立
COW2 的 parent-exit-before-child-write 场景。

各 profile 绑定自己的 kernel、ISO、SDK、构建配置与报告。内存 1G/5G 使用同一 ATA
大内核 ISO；容量使用普通内核和封存的 native supervisor；VM2/VM3 使用独立
`--vm1-probe` 镜像。不能把这些 profile 说成一张默认镜像的全部资格，也不能将
宿主达到预算上限的测试数量冒充真实客体同时运行数。

构建来自公开 preview-3 SDK，客体验收在 QEMU 中执行；完整工具版本、环境回执与
构建绑定保存在私有验证归档中。宿主套件各有自己的编译器与
适用范围；ASan/UBSan 不包含因 ptrace 限制无法运行的 LeakSanitizer。原失败与
关闭 LSan 后的同 binary 重跑分别保留，公开摘要说明此限制。kernel 页/对象回收
另有精确余额断言。

文档一致性检查通过：2,519 个本地链接、79 个 syscall 登记、73 个历史来源。
本轮 18 个新证据根清单全部独立核验通过；许可审计的 10 项材料通过，未决许可项
为 0。索引公共路径扫描和 `git diff --check` 通过。

**全库 `tests/report_manifest_check.py` 仍为 failed**：304 个目录 compliant、60 个
目录 grandfathered，另有 12 个历史目录产生 19 条错误。本轮 18 个目录均在 compliant
集合。对基线 `8165dce04fdf425566a6100fbd8fc2df49624188` 的独立复验确认，相关
156 个文件、4,364,454 字节的集合、Git mode 与完整内容全部保持原样；检查器本身也
与该主线逐字节相同。同一原始 `check_reports` 对重新提取的基线 12 目录及当前
12 目录运行，错误内容、顺序、重复次数与上述全库结果完全一致，没有新增失败。
这项结果证明非回归，不将全库门禁改称 PASS，也没有添加豁免或改写旧冻结报告。

实际原因是 8 个清单缺少平铺 version 1 结构，以及 4 个目录的 `files` 值采用
`{bytes, sha256}` 对象而非摘要字符串（产生 11 条错误）；泛化错误消息中的
“unsafe path or invalid hash”在这里不是新的路径越界证据。下表的完整目录树
身份在基线、独立重建目录及当前目录中均一致，供后续按原来源核对。

| 历史目录 | 文件数 | 相同的 Git tree OID |
|---|---:|---|
| `glibc_v2_cpython_material_delivery_20261127` | 6 | `9bd1a220b07b5f1305684436021b8c08e90724d4` |
| `glibc_v2_current_release_20261127` | 31 | `b076d15e4686bb1cfdb9dfab4859421b164b55a8` |
| `glibc_v2_daily_material_delivery_20261127` | 5 | `4d7895fbc82d85dfcc0281eb8da453abcad75ddc` |
| `glibc_v2_dash_material_delivery_20261127` | 5 | `20b9e6d16711b94b7cb20419bd367c5f89d35c1c` |
| `glibc_v2_gnu_make_material_delivery_20261127` | 10 | `8791a7dfb93cac9619728e4d633880132905841e` |
| `glibc_v2_release_upstream_source_20261127` | 6 | `7308755d9677e6ec9d7e076d8e523b90d44d3203` |
| `mobius_qt_v2_replacement_20261127` | 2 | `06728e0b969ac725a4f21e7c782572c2c27c44ce` |
| `mobius_widgets_v2_20261127` | 2 | `46a63f744f125c2707c5633740e71f7987dea06a` |
| `mobius_widgets_v2_guest_20261127` | 9 | `c9854f41d9da057a876f62a3bf4077bf8cd7328d` |
| `mobius_widgets_v2_reproducible_20261127` | 2 | `7bf247d608e1dca503fb36ca870065b03a34b14e` |
| `p1d_authenticated_distribution` | 69 | `7e8180d438a4e44a53a405545332b10028ddfaf2` |
| `p1d_main_integration` | 9 | `77d0011a98e6d24ad1297ac7833c8ab55b522783` |


## 重现入口

以下在配套 SDK wrapper 内执行，使用 `XOS_QMP_TRANSPORT=pipe` 和新的输出目录。
不能在运行期间修改源输入，也不能将旧系统清单改绑到新源码。

```sh
python3 scripts/build.py --output-dir build/foundation_gate_ata --capacity-probe --capacity-probe-mib 20
python3 scripts/build_task_capacity_probe.py --sdk build/foundation_gate_ata/sdk --output build/foundation_gate_capacity_probe
python3 scripts/build.py --output-dir build/foundation_gate_capacity --dynamic-terminal-supervisor build/foundation_gate_capacity_probe
python3 tests/task_capacity_guest.py --system build/foundation_gate_capacity --output build/foundation_gate_capacity_guest
python3 tests/ipc_grant_release_guest.py --system build/foundation_gate_ata --output build/foundation_gate_grant_guest --runs 3
python3 scripts/build.py --output-dir build/foundation_verified_vm --vm1-probe
python3 tests/vm2_pages_acceptance.py --system build/foundation_verified_vm --output build/foundation_verified_vm2_guest
python3 tests/vm3_lifecycle_acceptance.py --system build/foundation_verified_vm --output build/foundation_verified_vm3_guest
python3 tests/foundation_boot_guest.py --system build/foundation_gate_ata --output build/foundation_gate_boot_guest --require-new-capacity
python3 tests/foundation_memory_guest.py --system build/foundation_gate_ata --output build/foundation_gate_memory_guest
python3 tests/virtio_block_guest.py --system build/foundation_gate_ata --backend ata --output build/foundation_gate_ata_guest
python3 scripts/build.py --output-dir build/foundation_gate_virtio --virtio-block-instance 49
python3 tests/virtio_block_guest.py --system build/foundation_gate_virtio --backend virtio --output build/foundation_gate_virtio_guest
python3 tests/virtio_block_guest.py --system build/foundation_gate_virtio --backend virtio-transitional --output build/foundation_gate_transitional_guest
python3 scripts/license_audit.py --build build/foundation_gate_ata
```

## 失败、派生证据与未验证范围

下列失败过程分别保留了独立证据：[installer 预检](../reports/foundation_boot_runner_failure_20261129/README.md)、
[Virtio 启动](../reports/foundation_virtio_failure_20261129/README.md)、
[固件 queue 诊断](../reports/foundation_virtio_diagnostic_20261129/README.md)、
[ATA 条件编译](../reports/foundation_build_failure_20261129/README.md)、
[容量 POSIX 头](../reports/foundation_capacity_fixture_failure_20261129/README.md)、
[容量 bootstrap 入口](../reports/foundation_capacity_startup_failure_20261129/README.md)、
[容量 receipt 角色检查](../reports/foundation_capacity_layout_failure_20261129/README.md)、
[grant 准备阶段](../reports/foundation_grant_setup_failure_20261129/README.md)。
诊断捕获的旧 queue 0 全部位于 E820 type 2 保留区，没有在途 descriptor；这不是
任意固件 DMA 在 allocator 启用前已经退役的证明。

公开证据采用最小语义摘要：每个目录只有 README、report 和单一根 manifest，
陈述实际结果、计数、失败原因与适用范围，并以哈希绑定私有原件。完整日志、trace、
诊断捕获、宿主环境明细和二进制输出均不放入本轮公开证据目录。完整验证材料
单独私有保存；大 ISO、工作盘及可重建构建物保留原始哈希和大小。公开摘要不等同于
原始记录，也不使读者仅凭摘要即可独立复核全部运行细节。

失败不会被省略为通过；无执行时 manifest 的旧 runner 也不伪称具有该清单。
宿主旧文件差异、未使用声明/回调条件的窄范围等价及缺失绑定继续列明，不伪报
全部输入字节相同。既有冻结报告不改写。

本轮没有执行完整 glibc/pthread 扩容客体、SMP、长期压力、物理硬件或物理断电
资格，也没有发布新的 Release。既有 P0/Qt/GNU/runtime 证据与发行身份保持各自
范围。默认预算、固定兼容窗口和已验证固件 profile 是后续扩充的明确边界。

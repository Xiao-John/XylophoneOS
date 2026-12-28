# ABI分配与协作登记

2026-10-27。登记受xos_plan.md第一部分约束；这是当前分配记录，不是功能完成表。
实现/登记不一致时先核共享定义、调用方与证据，再修登记或实现；不能用改表掩盖ABI破坏。

## syscall号段

| 起始 | 结束 | 状态 | 责任范围 |
|---:|---:|---|---|
| 0 | 0 | reserved | 既有空位，禁止擅自使用 |
| 1 | 66 | allocated | 现有分配，逐项见下表；不重新编号 |
| 67 | 67 | allocated | 匿名虚拟内存 v1。VM3 恢复后的限定客体证据见[记录](../work_log/58b24599_vm3_lifecycle_sdk.md)，完整资格待验 |
| 68 | 79 | reserved | 内存线：VMA/映射机制 |
| 80 | 80 | allocated | 通用字节流授权；实现未验 |
| 81 | 81 | allocated | 通用受控 IPC；实现未验 |
| 82 | 82 | allocated | 受控设备 PIO；COM1 与 PC Speaker 资源见契约，未客体验收 |
| 83 | 83 | allocated | 受控 IRQ 事件；实现未验 |
| 84 | 86 | allocated | Interactium IPC channel readiness and service-name registration/connection |
| 87 | 87 | allocated | SL1 创建能力；P1-B 显式 modes 4/5 为版本 1 进程树累计预算和归因查询，见 [契约](process_tree_budget.md)。旧 modes 0–3 保持。 |
| 88 | 88 | allocated | 通用 IPC v1；IP2/IP3 有既有客体记录，IP4 bulk 可调用但本组合 guest 未运行，IP5 性能资格独立 |
| 89 | 89 | allocated | 自身进程/当前线程 CPU 时间，版本 1。计时来源和客体范围见[时间域](time_domains.md) |
| 90 | 90 | allocated | `sys_observe` v1：自身/直接子进程、持有 IPC 端点的有界只读观测；[契约](native_observation.md)，资格见专项记录 |
| 91 | 95 | reserved | 系统底座线：通用等待/信号/进程控制；其余接口尚未登记 |
| 96 | 111 | reserved | 显示/输入线的后续机制；现有65/66保留 |
| 112 | 112 | allocated | 设备授权线 v1 `sys_device`。Apple VZ 增加 13–15 空闲页借用。operations 1–11 保持；驱动管理 M2 追加 op16 `pci_boot_entry`（PC 只读启动清单，见[设备契约 §12](device_authorization_v1.md#12-pci-启动清单)）；F09 追加 12 `bootstrap_claim`，初始 Files 认领封存存储设备，virt 初始控制台认领 PL011，见[契约](device_authorization_v1.md)§10。已有[网络纵切限定客体证据](net_user_driver.md)，通用资格独立记录 |
| 113 | 127 | reserved | 设备授权线：后续机制 |
| 128 | 128 | allocated | F11 通用执行域 v1；F12 受控页/TLS operations 7–10；F13-A 显式上下文查询/生命周期 operations 11–15，见专项契约。 |
| 129 | 65535 | unallocated | 不存在私有试用号；先通过登记PR分配，扩大范围亦须明确登记 |

责任是模块角色，不代表已派出agent或允许同时改公共文件。预留不生成头文件常量、假函数、
成功桩或能力声明，也不保证未来一个需求一定需要新syscall。129以上未分配，不暗示ABI只允许16位。

## syscall逐项登记

sys87 modes 4/5 分别接收 `process_budget_config`（64 bytes）与
`process_budget_snapshot`（192 bytes），共享定义 `process_budget_abi.hpp`。
预算沿 fork/spawn/exec 保留所有祖先域；暂存页与仍有别名的资源也计费。
版本、权限、错误、生命周期和六维范围见 [P1-B 契约](process_tree_budget.md)。

sys51 显式 mode 1 为有界进程清理窗口，32 字节版本 1 请求，旧 mode 0 保持。
独占退出责任、30 秒单调 deadline 上限及失败/回滚语义见
[线程契约](threading.md#有界进程清理窗口sys51-mode-1)。

sys84–86 端点、待 accept 连接及发布名称在成功 exec 时按
[endpoint 生命周期](ipc_endpoint_lifecycle.md) 一起撤销，失败 exec 完整保留；
sys81 的显式 channel 继承仍由原契约约束。
sys84 create 与 sys86 connect 共用每 PID 4 个 pair 的额度（含 pending 与已 accept
连接），sys86 publish 每 PID 最多 2 个名称；超额返回既有 resources，失败不修改
输出或已建立对象。共享常量与两个 SDK manifest 同步，详见同一生命周期契约。

sys60 试行 bit32 扩展 entry 可显式保留通用通道，布局见 `process_exec_channel_entry`
和 [通道契约](channel.md)；默认 ABI 不变，尚未客体验证。
sys81 试行 action 4 对最多四个通用端点做原子检查与等待，布局见
`channel_wait_many_request` 和同一契约；尚未客体验证。
sys81 action 5 试行派生 fork 子进程双向通道，结构为 `channel_fork_pair`；
身份、额度和生命周期见同一契约，尚未客体验证。
action 6 由对端验证派生通道来源，结构为 `channel_fork_verification`；
见同一契约，尚未客体验证。

sys35 第三参数登记为 `process_tls_mode`：0 `building_child` 保留父进程设置
owned building 子进程主线程指针；1 `current_thread` 允许调用线程安装自身运行库
分配的线程指针，第一参数必须为当前 PID。其它模式拒绝。权限、地址与生命周期
校验见 [线程契约](threading.md#当前线程安装运行库线程指针)。本扩展供隔离 glibc
G2/G3 候选使用，SDK 单独记录能力与客体验证；不更换默认 libc。

sys41 第二参数 mode 1 为同进程目标线程 CPU 查询，使用独立的 56 字节
`thread_cpu_time` v1，mode 0 原 `thread_info` 保持。sys44 第三参数可显式
指向 32 字节 `thread_join_options` v1：mode 1 立即 try，mode 2 绝对单调
期限；第三参数零保留阻塞 join。未占用新编号、未复用保留位，sys89 v1/72
字节不变。权限、旧内核拒绝、输出 pin/超时回收、负 clock ID 身份与错误见
[线程契约](threading.md#有界-join-与目标线程-cpu-时钟issue-125)。

sys20 第三参数 bit0 为非阻塞，bit1 与第一参数为零共同选择显式
[wait-any](process_wait.md)；旧精确 PID 请求的 flags 0/1 保持原行为。

数值来源分别为内核基础syscall头与共享ABI头；此表锁定当前分配，自动检查捕获重号、漏项、
新增占用预留段而未登记，以及源码与本表偏移。allocated不等于完整POSIX或应用资格。

| 编号 | 符号 | 定义来源 |
|---:|---|---|
| 1 | `sys_write` | `src/kernel/include/xos/syscall.hpp` |
| 2 | `sys_exit` | `src/kernel/include/xos/syscall.hpp` |
| 3 | `sys_yield` | `src/kernel/include/xos/syscall.hpp` |
| 4 | `sys_send` | `src/kernel/include/xos/syscall.hpp` |
| 5 | `sys_recv` | `src/kernel/include/xos/syscall.hpp` |
| 6 | `sys_getpid` | `src/kernel/include/xos/syscall.hpp` |
| 7 | `sys_ticks` | `src/kernel/include/xos/syscall.hpp` |
| 8 | `sys_read` | `src/kernel/include/xos/syscall.hpp` |
| 9 | `sys_tasklist` | `src/kernel/include/xos/syscall.hpp` |
| 10 | `sys_kill` | `src/kernel/include/xos/syscall.hpp` |
| 11 | `sys_handle_write` | `src/shared/include/xos/process_abi.hpp` |
| 12 | `sys_handle_read` | `src/shared/include/xos/process_abi.hpp` |
| 13 | `sys_handle_close` | `src/shared/include/xos/process_abi.hpp` |
| 14 | `sys_image_info` | `src/shared/include/xos/process_abi.hpp` |
| 15 | `sys_image_read` | `src/shared/include/xos/process_abi.hpp` |
| 16 | `sys_process_create` | `src/shared/include/xos/process_abi.hpp` |
| 17 | `sys_process_map` | `src/shared/include/xos/process_abi.hpp` |
| 18 | `sys_process_start` | `src/shared/include/xos/process_abi.hpp` |
| 19 | `sys_process_abort` | `src/shared/include/xos/process_abi.hpp` |
| 20 | `sys_process_wait` | `src/shared/include/xos/process_abi.hpp` |
| 21 | `sys_process_stats` | `src/shared/include/xos/process_abi.hpp` |
| 22 | `sys_ipc_handles` | `src/shared/include/xos/process_abi.hpp` |
| 23 | `sys_block_read` | `src/shared/include/xos/process_abi.hpp` |
| 24 | `sys_block_write` | `src/shared/include/xos/process_abi.hpp` |
| 25 | `sys_block_sync` | `src/shared/include/xos/process_abi.hpp` |
| 26 | `sys_block_info` | `src/shared/include/xos/process_abi.hpp` |
| 27 | `sys_file_session` | `src/shared/include/xos/process_abi.hpp` |
| 28 | `sys_process_grant` | `src/shared/include/xos/process_abi.hpp` |
| 29 | `sys_heap_break` | `src/shared/include/xos/process_abi.hpp` |
| 30 | `sys_pipe_create` | `src/shared/include/xos/process_abi.hpp` |
| 31 | `sys_pipe_read` | `src/shared/include/xos/process_abi.hpp` |
| 32 | `sys_pipe_write` | `src/shared/include/xos/process_abi.hpp` |
| 33 | `sys_pipe_close` | `src/shared/include/xos/process_abi.hpp` |
| 34 | `sys_process_stdio` | `src/shared/include/xos/process_abi.hpp` |
| 35 | `sys_process_tls` | `src/shared/include/xos/process_abi.hpp` |
| 36 | `sys_debug_trace` | `src/shared/include/xos/process_abi.hpp` |
| 37 | `sys_process_delegate` | `src/shared/include/xos/process_abi.hpp` |
| 38 | `sys_thread_prepare` | `src/shared/include/xos/thread_abi.hpp` |
| 39 | `sys_thread_start` | `src/shared/include/xos/thread_abi.hpp` |
| 40 | `sys_thread_abort` | `src/shared/include/xos/thread_abi.hpp` |
| 41 | `sys_thread_info` | `src/shared/include/xos/thread_abi.hpp` |
| 42 | `sys_thread_begin_exit` | `src/shared/include/xos/thread_abi.hpp` |
| 43 | `sys_thread_exit` | `src/shared/include/xos/thread_abi.hpp` |
| 44 | `sys_thread_join` | `src/shared/include/xos/thread_abi.hpp` |
| 45 | `sys_thread_detach` | `src/shared/include/xos/thread_abi.hpp` |
| 46 | `sys_clock_monotonic` | `src/shared/include/xos/thread_abi.hpp` |
| 47 | `sys_sleep_until` | `src/shared/include/xos/thread_abi.hpp` |
| 48 | `sys_wait_word` | `src/shared/include/xos/thread_abi.hpp` |
| 49 | `sys_wake_word` | `src/shared/include/xos/thread_abi.hpp` |
| 50 | `sys_thread_stats` | `src/shared/include/xos/thread_abi.hpp` |
| 51 | `sys_process_begin_exit` | `src/shared/include/xos/thread_abi.hpp` |
| 52 | `sys_thread_profile` | `src/shared/include/xos/thread_abi.hpp` |
| 53 | `sys_boot_payload` | `src/shared/include/xos/process_abi.hpp` |
| 54 | `sys_pipe_wait` | `src/shared/include/xos/process_abi.hpp` |
| 55 | `sys_process_foreground` | `src/shared/include/xos/process_abi.hpp` |
| 56 | `sys_process_cancel` | `src/shared/include/xos/process_abi.hpp` |
| 57 | `sys_process_fork_prepare` | `src/shared/include/xos/process_abi.hpp` |
| 58 | `sys_process_fork_commit` | `src/shared/include/xos/process_abi.hpp` |
| 59 | `sys_process_fork_files` | `src/shared/include/xos/process_abi.hpp` |
| 60 | `sys_process_exec_commit` | `src/shared/include/xos/process_abi.hpp` |
| 61 | `sys_process_exec_prepare` | `src/shared/include/xos/process_abi.hpp` |
| 62 | `sys_process_guard` | `src/shared/include/xos/process_abi.hpp` |
| 63 | `sys_random_bytes` | `src/shared/include/xos/process_abi.hpp` |
| 64 | `sys_clock_realtime` | `src/shared/include/xos/process_abi.hpp` |
| 65 | `sys_display` | `src/shared/include/xos/display_abi.hpp` |
| 66 | `sys_display_present` | `src/shared/include/xos/display_abi.hpp` |
| 67 | `sys_vm` | `src/shared/include/xos/vm_abi.hpp` |
| 80 | `sys_stream_lease` | `src/shared/include/xos/process_abi.hpp` |
| 81 | `sys_channel` | `src/shared/include/xos/process_abi.hpp` |
| 82 | `sys_pio_grant` | `src/shared/include/xos/process_abi.hpp` |
| 83 | `sys_irq_event` | `src/shared/include/xos/process_abi.hpp` |
| 87 | `sys_process_authority` | `src/shared/include/xos/process_abi.hpp` |
| 88 | `sys_ipc_v1` | `src/shared/include/xos/ipc_v1_abi.hpp` |
| 89 | `sys_process_cpu_time` | `src/shared/include/xos/process_abi.hpp` |
| 90 | `sys_observe` | `src/shared/include/xos/observation_abi.hpp` |
| 112 | `sys_device` | `src/shared/include/xos/device_abi.hpp` |
| 128 | `sys_execution_domain` | `src/shared/include/xos/execution_domain_abi.hpp` |
| 84 | `sys_ipc_endpoint` | `src/shared/include/xos/process_abi.hpp` |
| 85 | `sys_ipc_wait` | `src/shared/include/xos/process_abi.hpp` |
| 86 | `sys_ipc_name` | `src/shared/include/xos/process_abi.hpp` |

F28 为 sys84 分配 action **4** `query_peer_budget`，状态 **allocated**；沿用既有
generic endpoint 的真实双方权限。共享 `ipc_peer_budget_abi.hpp` 定义 version 1、
288-byte snapshot：version/size、peer PID/image_generation、count/reserved、32 个
升序累计预算域 ID。输入除 version/size 全零；失败不写输出，旧内核返回 invalid。
包括全部祖先域，零域不虚构根身份；该机制不设置服务额度或授予新权限。原 action
0–3 保留。完整语义见[端点预算身份契约](ipc_endpoint_lifecycle.md#对端累计预算身份)，
host 与 native probe 编译证据见 [a9cad531](../work_log/a9cad531_f28_ipc_peer_budget_identity.md)。

sys52 mode 0 保持每进程 4 个线程；mode 1 的 24-byte v1 request 显式选择
4–32；mode 2 复用该请求显式选择 4–128 与 `0x220000000000` 高地址 arena。
首次成功预留后 limit 与 arena 同时固定，详见[容量契约](resource_capacity.md)。
sys21 mode 1 的原 64-byte `resource_limits` 布局不变，flags 位 8 表示 mode 2。

sys67 operation 6 为显式 VMA capacity 查询；64-byte v1 request 保持，address 指向
128-byte、8-byte 对齐的 v1 `vm_capacity_info`，length=128，其余操作字段和保留位全零。
返回实际分类限额、片段用量及逻辑保留/提交字节；旧 op0 仍返回0，旧内核拒绝 op6。
native `vm_capacity` / glibc `<xos/vm.h>` 使用同一布局与原生错误域。完整权限、COW
输出原子性与字段表见 [VMA 契约](virtual_memory_areas.md#explicit-capacity-query-sys67-operation-6)。
F22 扩大 operation 5 `unmap` 的一次释放范围，沿用现有请求、错误和授权。
`maximum_page_batch` 仍为 commit、protect 与 decommit 的范围页数上限。
unmap 按单进程页上限处理映射叶项，仍执行 grant、pin、所有权及片段预检。

F22 分配 sys67 operation 7 `demand_zero`。64 字节 v1 请求以 address、length
指定当前进程自身未提交的匿名保留区，protection 为 R 或 RW。其他字段沿用
保留零值。成功返回 0，首次 CPU 访问和内核输出按实际驻留计费。
普通 native QEMU 通过首次访问、跨页输出回滚、等待 pin 与 fork 的定向验收。

F22 分配 sys67 operation 8 `map_pager`、operation 9 `unmap_pager`，
sys88 action 28 `pager_supply`，以及 IPC v1 `endpoint_create.flags` bit 0
`page_fault`。请求、资格与权限见[用户态只读页提供者](file_pager_v1.md)。

F23 沿用 sys67 已登记 pager map 和 sys88 action4。具有在线绑定的映像按实际消费者
线程预留现有待处理调用槽，首次映射及后续 thread prepare 原子准入，最多 8 个线程；
线程 reap 或最后一个在线绑定关闭时归还对应预留。F22 多线程消费者继续使用同一
故障与供页记录，同页首次成功供页完成相符的全部等待，其他已交付 token 失效。
调用池上限、查询布局、普通端点队列上限和错误号沿用原分配。
保持旧 VM 操作、IPC 查询掩码和 Files wire 布局。

## F23 IPC handle profile 认领

F23 IPC handle 线分配 sys88 action **30** `handle_profile`，状态 **allocated**；
客体验收状态见专项工作记录。该操作使用独立 32 字节请求，
依次为 IPC v1 header（16 字节）、u32 limit、u32 reserved0、u64 reserved1；
请求地址须 8 字节对齐，所有保留字段和 arg3 必须为零。只选择当前进程映像的 IPC v1 handle 准入上限；
默认 8，可显式单调提升到 16，重复选择当前额度幂等，不支持降额。查询是只读的，
`query_features.max_handles_per_process` 始终报告当前映像的实际限额。未选择的旧
应用保持 8；已显式选择扩容的进程若调用旧版 SDK 查询包装器，旧包装器会因其
固定等值校验拒绝 16，故扩容进程及其组件必须使用支持该 profile 的 SDK。旧内核
返回 unsupported，调用者可保留默认 8；未知参数、地址、版本与保留字段沿用 IPC
现有错误和无部分修改规则。各类型 handle 共享限额，delegate 使用目标映像限额；
成功 exec 与新建子进程恢复默认，失败 exec 不改变限额。全局资源池、已有操作和
资源快照布局及值不变；额度不预留全局资源。实现分支与 pipe 线分别修改 IPC
和 pipe 段；跨线整合、生命周期和真实客体证据随实现 PR 交付。

## F28 grant 引用只读观察认领

sys88 action **31** `grant_reference_snapshot` 状态 **allocated**，由 F28 通用
IPC 机制线负责。已有 action27 仅为 supervisor 查询全局池，不能表达普通 holder
所需的单对象退役状态；action24 仅释放自身，action23 会撤销其他 reader 映射。
因此新增只读观察，不扩展回收、授权或异步撤销机制。

请求/响应固定40字节、8字节对齐：IPC v1 header16、u64 handle、u32 holders、
u32 mappings、u64 reserved。version1、size40、arg3及所有保留字段为零；输入
两个 count 为零。仅凭调用者当前持有的真实 grant handle 查询，不需要 manage。
输出含自身的全对象 handle 引用数和 mapping 记录数，不返回身份、地址或页内容。
重复 handle 分别计数，不按 PID 去重。未知版本、非法形状/地址/handle 与 closing
调用者沿用现有错误，失败不写输出，不改归属或额度。旧内核返回 unsupported；
现有 feature mask/query flag 不变。SDK `query_grant_references` 同步提供。
布局、快照并发边界与退役条件见[grant 契约](ipc_grant_release.md#holder-authenticated-reference-snapshot-f28)。
该模块定向 host 生命周期已验证，当前组合 guest 资格另记，不继承历史报告。

F22 共享只读页认领 sys67 operation **10** `map_pager_shared` 和 sys88 action
**29** `pager_supply_grant`，状态为 `allocated`。op10 使用 op8 的 64 字节请求和
字段约束。action 29 使用对齐的 48 字节请求，IPC v1 头后依次为 u64 故障 token、
u64 grant handle、u32 grant 内页号、u32 reserved0、u64 reserved1，arg3 和保留域
为零。当前提供者可用自己创建的不可变、可读 grant 完成已交付的 op10 缺页；发布
R+NX 页，按消费者计逻辑驻留与预算。只授予只读别名的可写 grant 保持不可用。
op8 默认复制，op10 可用 action 28 复制或终止，两者使用 op9 完整解除。
旧内核对 op10、action 29 返回现有 `invalid` 和 `unsupported`，既有查询掩码不变。
[共享页契约](file_pager_shared_v1.md) · [客体验收](../work_log/0b144d90_f22_shared_pager_guest.md)

F22 文件页私有 COW 认领 sys67 operation **11** `map_pager_private`，状态为
`allocated`。沿用 op8 的 64 字节请求、授权和整段 op9 解除。映射逻辑可写且 NX，
只有用户 CPU 读、写冷页可触发供页。现有 action 28 可复制或结束，action 29 可用
不可变 grant；共享 backing 的硬件叶项先只读，首次写入走现有私有 COW。
准备用户输出和共享引用按现有额度与回滚契约计费。旧内核返回 VM `invalid`，
op8、op10 的只读权限、IPC 查询与 Files 布局保持。
[客体验收](../work_log/3cc93051_f22_private_pager_guest.md)

sys85 mode 4 为调用者当前 Files 回复端点的绝对期限等待。
[端点生命周期契约](ipc_endpoint_lifecycle.md#文件回复等待)
的 Files mode 4 保持；generic 端点新增 sys85 mode 5 `receive_until` 与 mode 6
`send_until`，第三参数是绝对单调纳秒期限。就绪优先，未就绪且到期返回现有
thread timeout；零期限立即检查，最大 u64 无限。布局及旧 mode 0–4 不变。

## 待实施的具体预分配

sys54 的管道显式截止时间扩展已由 dash_c1 `pipe_probe` raw 模式客体验收（过期截止返回 thread_error_timeout(-13)，2026-11-10 C1 23/23 全绿）；console 等待因 C28 撤回，详见
`e04_loader_sdk.md`；原第三参数为零时的行为保持。

PX4-A 提议认领如下；本分支未合入前不构成全项目登记，不生成源码常量或能力：

| 编号 | 拟用符号 | 责任角色 | 状态 | 实现PR |
|---:|---|---|---|---|
| 67 | `sys_vm` | VM负责人；匿名私有VMA v1 | allocated | 已实现，完整资格待验。[契约](anonymous_vm.md)与[恢复记录](../work_log/58b24599_vm3_lifecycle_sdk.md) |
| files op 29 | `file::op::set_metadata` | 文件/包管理共用服务；FAT 诚实子集 | allocated (M1) | [契约](file_metadata_v1.md)；`tests/file_metadata_guest.py` |
| files op 30/31 | `file::op::read_at/write_at` | G3 文件模块；显式位置，不改共享 offset | allocated | [契约](glibc_files_v1.md#定位读写与目录流)；`tests/glibc_files_extra_host.py` |
| files op 32 | `file::op::remove_directory` | 在同一请求内确认目标为目录、为空并移除 | allocated | [路径变更](glibc_files_v1.md#路径变更)；`tests/fixtures/glibc_g3/path_mutations.c` |


claimed必须位于对应reserved段，不能与现有接口或其他认领重复；不生成源码常量或能力。
实现PR再将该号从认领表移到逐项分配表，并拆分号段：该号allocated，其余仍reserved。
分配不等于验收通过，已实现但未验的能力仍按专项状态标明。

## 服务协议命名空间

| 命名空间 | 当前分配/版本 | 下一项登记责任 |
|---|---|---|
| files op | wire v2、op1–36、44–46；20clone_session、21anonymous、22seal、23/24维护、25truncate、26cwd_set、27cwd_get、28resolve_path；29 set_metadata；30 read_at、31 write_at、32 remove_directory；33 resource_snapshot；34 retain_pin；35 storage_snapshot；36 application_volume；44 storage_recover；45 rename_noreplace；op2 请求 bit12 为 list_identity；op3 请求 bit13 为 stat_check_exec，成功响应 bit3 为 stat_exec_checked | 文件/包管理共用服务；26由已认证parent_pid约束构造子继承；[文件身份与查询](file_identity.md)、[op29](file_metadata_v1.md)、[op30–32](glibc_files_v1.md)；[op33](files_resource_observation.md)、[op35](block_backend.md#f27-生产块设备观测)、[op36](application_files_service.md)；37–43 保留供在途 F26 协调，46 read_pin_snapshot 见[只读块](files_pin_snapshot.md)，下一未分配操作从47协调登记 |
| application volume payload | Files op36 内层 v1；request3760/response3760，metadata104；actions1–17，read/write64位offset，data3600；状态0–16，17仅SDK本地transport_error | F26；父子认证会话授权、持久UUID/对象/代次、打开引用和恢复失效见[应用卷服务](application_files_service.md)；旧服务拒绝未支持操作，原Files v2外层不变 |
| display action / operation | v1控制action0–9、request operation1–6 | 显示负责人；Qt通过用户态display_client接入，不另造同名内核接口 |
| startup/exec | startup1/2/3、.xos.exec/v3身份标记；试行 startup2 flag bit16 与 reserved 承载 terminal send handle，仅限只读 `.xos.tty` v1 opt-in | loader/SDK负责人，升级须说明旧二进制准入/拒绝与迁移；glibc 终端接收 v2/v3 的受限客体资格见 [e6b8c410](../work_log/e6b8c410_glibc_terminal.md)，出站继承单独推进 |
| glibc terminal | 既有 startup kind5 正式命名为 terminal；CRT capability bit1；libc 本地 TCGETS/TCSETS/TCSETSW/TCSETSF=0x5401–0x5404，FIONCLEX/FIOCLEX=0x5450/0x5451 | [glibc_terminal_v1](glibc_terminal_v1.md)；复用 native terminal v2，glibc termios 逐字段转换，实际资格按独立工作日志 |
| GNU spawn FD receiver | 保留 startup v3 和 `.xos.exec`。预分配只读 PT_LOAD 中的 ELF `.xos.fd` v1 记录 32 字节，按小端依次为 u64 magic `0x3150434446534f58`，u32 version=1、size=32、最大行数、FD 槽上限、对象槽上限、reserved=0。各额度为 32..512 的 32 倍数。 | F23 GNU spawn 分支。新发送端在同一已打开映像上检查接收端容量，构造前拒绝超额或坏声明。只声明文件描述符接收能力，原授权、startup 字节布局、16 KiB 总额与 syscall 保持。无声明的 v3 对象可接收至多 32 行，FD 与对象索引均须在 0..31，原生 exec 与旧调用者沿用各自兼容入口。 |
| boot_info | v1 64字节；显示扩展v2 112字节；平台扩展v3 176字节；payload descriptor独立 | v3保留前112字节，112处48字节CPU拓扑、160处16字节DMA remapping；只传规范化事实，原始ACPI留在loader。v1/v2继续准入；旧内核拒绝v3。详见[启动契约](../architecture_and_boot.md#平台扩展-v3) |
| dynamic identity / generation | ELF note `XOS\0`/`0x584f5301`，identity v1 128字节；generation v1 header128/object512，最多12对象 | [准入组件](dynamic_admission_v1.md)；[公共 GNU 启动](public_dynamic_runtime_v1.md)；文件格式独立于 syscall，具体组合按对应产物验收 |
| Pumpkin catalog / dynamic capsule | capsule v3 增加64字节 authority binding；PCQ1/version1 request40/reply784；PPR1保留1592/1560字节，新增op12/13 | [持久 catalog authority](pumpkin_catalog_authority.md)；旧操作编号不变，旧动态组合须重建并核对 native ABI；不新增 syscall |
| xypm publisher bootstrap | XYPMSUP1 magic，96字节消息，offer/broker/connected/delegated四阶段 | 冻结 distribution_startup.hpp 先随C foundation交付；真实parent/broker核验与PPR12 role proof不可省略，D发行实现另行验收 |
| endpoint/PID/TID | 内核按生命周期分配的运行时身份 | 不预留静态数字给Qt，不以程序名或客户端自填身份授予权利 |
| SDK manifest | process_extensions与display_extensions等能力/输入标识 | 普通/线程生成器同步；reserved不登记为supported |
| net 服务协议 | v1 information/transmit/receive/stop，raw Ethernet 1514 字节 | 用户态 VirtIO-net。[纵切契约](net_user_driver.md)记录 ARP、IRQ 与 reset 的限定客体验收 |
| net2 服务协议 | v2 64字节header，1024字节payload，operations1–9，原生TCP/UDP连接与认证多会话 | 网络用户态线。[v2 契约](net_service_v2.md)与[多应用复验](../work_log/69b0e274_network_guest_readiness_and_window.md)登记已验范围。v1 诊断显式隔离，沿用既有 syscall |
| net2 N4 预览扩展 | v2 可选 operations10–14，配置快照 48 字节、写配置 16 字节、直接 A 结果 24 字节，错误 -211 至 -217 | 仅显式构建并经受信 controller 启用。客户端先询问 configuration，旧镜像可返回 unsupported。保留 operations1–9。[N4 线格式](network_n4_v1_proposal.md#21-n4-静态解析预览线格式) |
| net2 TCP 扩展 | v2 可选 operations15–17：capabilities 16 字节、readiness 32 字节、shutdown_write 空负载 | [TCP readiness 和半关闭](net_service_v2.md#tcp-readiness-和写半关闭扩展)。先查询 capability，旧服务 unsupported 保留原阻塞传输；不改变地址授权，不包含事件订阅 |

2026-11-12 用户授权将本轮实现交付与 guest 资格分开：sys88 actions 19–23 沿用 PR #112 公开 grant
create/delegate/map/unmap/close（delegate 保持同值句柄），supported mask `0x1f` 表示可调用机制；SDK manifest
另列 bulk `guest_qualification=not_run`。sys112 沿用操作 1–11，不另占号，有限资源与
配置快照按其契约 §9 登记。旧客体和 IP5 性能记录不重绑，不以 feature 位表示已通过验证。

2026-11-29 F09 追加 sys112 operation 12 `bootstrap_claim`，请求仍为 v1/64 字节、
输出仍为 56 字节，无输入且 token=0；不增加错误数值。授权为内核初始 Files 身份与
构建封存设备实例，固定 QUERY | MMIO | DMA；普通进程和 supervisor 均无此权利。
SDK 导出 wrapper 与 manifest operation；旧内核返回 INVALID，调用方失败关闭。
存储设计和 guest 入口见 [block_backend](block_backend.md)，不得从支持位推导平台资格。
virt 初始控制台另有固定 QUERY | MMIO 的单页认领，使用同一操作与结构，
与 Files 的授权分离，见[启动设备与控制台](#virt-启动设备与控制台)。

2026-12-28 合流时，M2 追加 sys112 operation 16 `pci_boot_entry`。原始 supervisor 通过
v1 请求按索引获取本次 PC 引导的 PCI 身份。输入沿用 16 字节 `device_resource_input`，
独立输出 `device_pci_entry` 为 32 字节。旧内核返回 INVALID，用户态跳过依赖该清单的
启动。SDK 清单和封装同步更新，详见[契约 §12](device_authorization_v1.md#12-pci-启动清单)
和[客体记录](../work_log/8b64dd81_driver_inventory_m2.md)。

每个op只在其服务/协议版本内解释，不与syscall共用“全球号表”。上述服务具体布局仍以
共享头和专项契约为准；若新需求改变结构，必须独立评估版本/尺寸/向后兼容，不只抢新编号。

## Files wire v2 · 目标不存在时改名

2026-12-27，Files op45 `rename_noreplace` 已分配给真实工作盘的无覆盖移动。
沿用 op16 双路径布局，handle、flags、reserved 和 offset 均为零。
在 Files 服务的同一次变更中确认目标不存在并保留源对象身份。
目标已存在（包括与源同一对象）返回 `exists`（-9）。授权、维护、恢复和
目录祖先限制沿用 op16。旧服务返回 `invalid`（-2），客户端不得回退到可覆盖
的 op16。普通 rename 的既有行为保持。详见[文件身份契约](file_identity.md)。

## Mobius desktop session control v1（MU1 xsh 与 Pumpkin 预览）

Mobius 会话控制器与指定桌面在 sys81 两条定向 channel 上使用私有 v1 协议。
帧为 128 字节请求、448 字节响应，操作 1–5 为请求，6–10 为结果或事件，
sys90 绑定两端映像代际。版本、保留位、容量和错误语义见
[会话契约](mobius_session_control.md#9-xsh-预览实现)。
独立于 Interactium 的 owner/launcher 准入和窗口协议。

### MU3 安装应用声明 v1

2026-12-27 登记 [Mobius 应用目录](mobius_installed_apps.md)。XPK 内普通 data 文件
`usr/share/<id>/mobius.json` 使用独立的版本 1，图标可选。桌面和会话控制器沿用
MU1 的 launch 请求，线路上只传应用 ID。xypm v1 数据库、包布局和 syscall 沿用现有分配。

## Mobius / Interactium copied multiwindow v1

P1-G preserves existing user-space wire version 1, message types 1–14, 48-byte
headers and at most 4096 copied bytes over sys84–86. Authenticated peer PID,
session and owned window tokens delimit create/configure/focus/frame/input/close.
Four sessions, eight window records per session and eight drawable surfaces
**globally** are bounded. F29 reserves one first drawable per session slot;
extras borrow only the unreserved remainder, so an isolated client can use five
of the eight slots without preventing another session's first window. This
admission rule changes no wire layout or physical pool capacity. Multiple application surfaces are composed into the
existing exclusive display-v1 scanout; `display_extensions.surface_count=1`
continues to describe that final scanout, not the application count.

The [multiwindow contract](mobius_multiwindow.md) defines private staging,
derived damage, premultiplied pixels, press-owner input, resize frame retirement
and owned close. `close_request` now destroys the caller-owned window instead
of returning a false success; it does not terminate the app. No reserved field,
wire operation or syscall is repurposed. Independent ordinary/threading SDK
[guest qualifications](../reports/p1_g_multiwindow_20261128/README.md) preserve
previous single-surface reports as separate evidence.

F29 explicitly negotiates hello capability bit0 `shared_tiles` within wire v1.
New user-space operations 15 `acquire_shared_buffer`, 16 `write_shared_tile`, and
17 `release_shared_buffer` are allocated to Mobius shared uploads. The binding is
16 bytes (`grant_handle:u64`, `bytes:u32`, `reserved:u32`); the shared tile is
56 bytes (unchanged 40-byte tile, `buffer_token:u64`, `buffer_offset:u32`,
`reserved:u32`). Release uses the binding with bytes/reserved zero. No existing
reserved field or message is repurposed. Zero-capability clients retain copied
tiles. The client receives only rights 3 of one 64 KiB service-managed sys88
grant, after explicit delegation consent; lifetime and validation are defined
in the [shared upload contract](mobius_multiwindow.md#shared-upload-buffer-f29).
Kernel numbers and syscall layouts are unchanged; matching guest qualification
must accompany the new source/SDK/image, not the historical P1-G report.

The #699 user-space wire also carries file_drag_begin=18, file_drag_cancel=19,
file_drop_poll=20, file_drag_status=21, file_drop_complete=22 and cursor_shape=24.
The [file and cursor contract](mobius_multiwindow.md#file-offers-and-cursor-messages)
describes the 3096-byte drop reply, owner checks and one-shot completion.

### MU2 desktop window control

Interactium wire v1 assigns hello bit1 `capability_shell_windows` to an
authenticated desktop and bit2 `capability_close_event` for clients accepting
a cancellable close notification. It assigns operations 25 `application_windows`
and 26 `manage_window`, and input kind 6 `close`. These are user-space
messages. See the [MU2 contract](mobius_multiwindow.md#resident-desktop-window-control-mu2).
The existing owner-only focus and close messages keep their original meaning.

MU2 also reserves hello bit3 `capability_input_state` and operation 27
`input_state` for a focus snapshot with one ordinary owner-only input poll.
The request is empty. The response is u32 flags (bit0 focused, bit1 event
present), u32 reserved-zero, then the unchanged input payload or zeroes.
The service never returns another client's focused object or identity.

MU4 reserves hello bit4 `capability_text_clipboard`, operation 28
`clipboard_write` and 29 `clipboard_read`. The target is the focused
application window. The 16-byte prefix carries the delivered shortcut
sequence, offset and total. See [the clipboard contract](mobius_clipboard.md)
for consent, transfer bounds, atomic publication and session lifetime.

MU6 reserves hello bit5 `capability_appearance` with bit3, operation 30
`publish_appearance` for the authenticated desktop and operation 31
`input_appearance` for an owner's input poll with a 16-byte appearance
snapshot. The original operation 27 keeps its 56-byte reply. See
[session appearance](mobius_appearance.md) for publication and persistence.

The separate [desktop admission protocol](desktop_admission.md) uses existing
sys81 control channels and sys90 observation. `interactium_control_abi.hpp`
registers user-space version 1, 56-byte requests / 32-byte responses and operations
initialize=1, authorize=2, revoke=3, attach_launcher=4, detach_launcher=5. These
operation numbers are local to this private protocol, not sys88 or the window
wire. The native SDK manifest declares PID/image-generation admission, one
reserved desktop plus three application slots, one connection per PID, a
two-second hello deadline and one explicit-launch activation. Matching guest
qualification remains separate; no old report is relabeled for this change.

## P1-H / P1-K1 协作认领（2026-11-28）

本节只协调下一实现的公共接口；`claimed` 不生成源码常量、能力位或资格。
实现 PR 须同时交付共享头、调用方/服务、SDK 清单、契约与真实客体证据，
再将实际接口移入上方服务命名空间。现有 syscall 编号、布局和保留号段不变。

| 接口 | 认领者与文件范围 | 版本、用途和兼容 |
| --- | --- | --- |
| Net2 operations 19 `readiness_bind` / 20 `shutdown_read`；capability 掩码 `0x4` / `0x8` | P1-H 网络线；`net_service_abi.hpp`、Net2 service/client、glibc socket bridge | claimed；capabilities 请求 flags=1 显式选择 revision 2，flags=0 保持旧 revision 1 与原能力位。旧服务拒绝 flags=1 时回退旧查询和有限等待。复用 sys88 grant，不新增 syscall。op19 的 32 字节响应绑定 4096 字节只读客户端页、session generation；页的有效结构为版本 1、128 字节，含序列、采样单调时间和两个绑定 handle 的 readiness/result。op20 是同 socket 所有权的无负载读方向关闭；readiness 的 `0x40` 只在新版页出现，旧 op16 mask 保持。 |
| sys54 `sys_pipe_wait` 的显式 query mode `1ull << 63` | P1-H/P1-K5 共用机制；kernel pipe dispatch、`process_abi.hpp`、SDK、glibc poll | allocated；[pipe_status_v1](pipe_status_v1.md) 已有独立 native guest 资格；arg1 为调用者已持有的 pipe token 或 pipe stdio route，arg2 为模式值，arg3 指 32 字节版本 1 `pipe_status_snapshot`。旧 arg2=0–4096 的等待/期限含义不变，旧内核拒绝新模式。只读当前方向 byte count、方向和 peer_closed，不消费数据、不创造授权；console 拒绝。 |
| glibc `xos/sleep.h` 的 `xos_sleep_query` / `xos_sleep_interrupt` | P1-K1 运行时线；glibc XOS sleep adapter、公共头和 SDK manifest | allocated；[libc_timed_waits](libc_timed_waits.md) 已有静态 GNU libc 的真实客体资格，共享 libc 的新 API 尚未独立验收。版本 1、48 字节精确 sleep ticket，绑定 PID/TID/sequence/deadline。复用 sys48/49，既有正常 nanosleep/clock_nanosleep 保持；新机制是同进程显式中断，不是 POSIX 信号或 pthread_cancel。 |

Net2 页只对认证会话授予 read 权；服务保留写映射，连接、grant 和映射生命周期
须覆盖关闭、撤销、服务死亡和资源耗尽。seqlock 一致不等于状态新鲜：`poll(0)`
可以使用有效正就绪提示，但不能把调用开始以前的负快照当成本次 not-ready；
没有本次新鲜负快照时返回明确的 unknown/EAGAIN。有限等待沿用调用者原始绝对
期限；超时和迟到回复不能增加预算。回滚到旧服务不得把缺失能力伪造成成功。

pipe snapshot 固定为六个 u32（version、size、readable、writable、flags、reserved）
和一个 u64 reserved2，共 32 字节。flags 分别为 read_end=1、write_end=2、peer_closed=4；
未持有方向的 byte count 必须为零。先核调用者所有权，再验证可写输出和 header，
最后在同一个内核临界区采样并返回；无管道句柄、无效版本/保留位、不可写输出均真实失败。
读端 EOF 是 readable=0 且 peer_closed，写端 peer_closed 对应 EPIPE；关闭/exec 立即可见。

sleep ticket 的字段固定为四个 u32（version、size、reserved、reserved2）和
四个 u64（pid、tid、sequence、deadline_ns），合计 48 字节；所有 reserved 必须为零。
只允许查询和中断本进程当前已登记的 wait，陈旧 ticket 返回 ESRCH，重复中断返回
EALREADY，跨 PID 返回 EPERM，仍登记但已到期限返回 ETIMEDOUT。sequence 不回绕，fork 不继承活动 ticket；失败不影响
后续 wait。相对等待被中断时报告剩余单调时长，绝对等待不改 rem；clock_nanosleep
直接返回错误码且保持 errno。缺少新 API 的旧 SDK 保留原非中断语义，不能冒称支持。
四个活动槽满时返回 EAGAIN，序号耗尽返回 EOVERFLOW；线程退出清理必须验收。pthread_cancel 保持现行 ENOTSUP。

## P1-K2 / P1-K5 后续协作认领（2026-11-28）

本节 `claimed` 只协调实现，不声明能力或目标资格；没有新增 syscall 编号。

| 接口 | 角色与文件范围 | 语义和兼容 |
| --- | --- | --- |
| sys34 `sys_process_stdio` arg2=`1ull << 63` 独立 pipe 批量 transfer | P1-K5；kernel pipe/process、`process_abi.hpp`、native loader/SDK 和匹配 glibc spawn | allocated；[independent_pipe_transfer](independent_pipe_transfer.md) 已有 native 与静态 GNU 的独立客体资格，共享动态组合另验。arg1 只能是调用者拥有的 building child，排除 fork/replacement pending；arg3 指版本 1、144 字节请求，四个 u32 header（version,size,count,reserved）后接 16 项 {u32 source,target}。输入 target 与未用项皆零，source 为 caller 持有且去重的 private pipe token；整批验证和输出准备成功后一次增加 child 引用并返回 target。旧 stdio mode0–2 不变，旧内核拒绝新模式。 |
| `xos_fork_control_offer` wire v1（128 字节） | P1-K2 fork/controller 线；native loader control、glibc process adapter | claimed；复用现有受保护 launch channel 容量，独立 magic/type，不改既有 READY/ACK message 布局。header u64 magic、u32 version,size；五个 u64 controller_pid,child_pid,generation,nonce,deadline；两个 u32 ready_handle,ack_handle；40 字节 launch artifact；三个 u64 reserved。fork child 必须核内核认证对端、同 artifact/代次和绝对期限后才接受新 controller 并发 READY。 |
| sys81 `channel_action` 7 `create_extended` | P1-K2 terminal/controller 组合；kernel generic channel、native SDK、launch control | claimed；显式 opt-in 的普通单向通道创建，仍使用原版本 1、32 字节 `channel_create`，reserved 与 syscall third 均为零。调用此动作时 owner 的总 generic channel 上限为 6；旧 action0 create 的 4 条上限不变，fork_pair 的 8 条总上限不变。旧内核拒绝未知 action7。 |

`create_extended` 只协调 terminal 控制对、应用对与独立 READY/ACK 对的有界组合。
控制者仍只能连接自己或其受控制的活子进程；不会放宽 peer、authority、capacity、
pending/replacement、全局端点池或 P1-B 树预算规则。第七条扩展 create 必须失败，
已有六条时普通 create 也不能增加；从六条派生两条 fork 通道仍受总八条限制。
默认 SDK/launch 调用不自动扩容，只有显式选择的 terminal + dynamic launch 组合使用。
same-PID exec 继续使用 sys60 bit32 和原最多四条 preserve list，terminal 对与
READY/ACK 对须分别验证；没有变更 sys56 cancel 或增加 terminal wire opcode。
实现 PR 须给出旧 action0 的原限制回归、extended 第六/第七边界、预算/失败回收、
真实 terminal I/O 与动态 exec/fork 组合证据，再更新资格状态。

pipe transfer 不复制对象或扩充 authority；token 仍由 PID membership 限权，同一对象
的别名保留。16 个 native pipe references（含 stdio）保持；F23 将全局 pipe objects 上限扩大为 64，
不承诺 32 个独立对象。预检、COW 输出准备和批量 retain/copyout 之间不得出现部分成功；
失败不改输出或引用数。原对象的 owner/budget_mask 不变，新增引用不凭空返还树预算，
最后引用关闭才按原规则归还对象 credit。loader 后续失败通过 abort 回收整批。
SDK transfer option 默认关闭，原 caller 的 unrouted pipe 拒绝行为保持；匹配并验证的
GNU FD snapshot 路径才显式开启。startup v3 与 same-PID exec handle 保持路径不变。

fork migration 由 parent 为其真实 fork child 创建新的有界 controller 通道；child
不得继承或冒用 parent 的上游 controller 端点。parent 释放 Files 锁后才等待新 READY；
任何验证、期限或 READY 失败均 kill/wait 清理，不能把半建立 child 当作成功返回。
终端 actor dynamic exec 为独立协议和独立 PR，不用 console/Files 资格代替。
实现前后都保留原非 shared fork 和失败 exec 的权限/句柄契约。

## P1-F 撤销记录回收认领（2026-11-28）

Net2 operation **21** `peer_policy` 由 P1-F ClarkE 生命周期线认领；状态为
`claimed`，不在本登记提交中生成常量、能力或运行资格。操作 19/20 与
revision 2 capability `0x4`/`0x8` 保留给上述 P1-H，P1-F 不复用这些编号或位。

请求保持 Net2 wire v2 的 64 字节报头，带四个 u32 的 16 字节独立负载：
`revision=1, size=16, action, reserved=0`。action 0 查询时 object 必须为零；
action 1 回收时 object 是非零、非 controller 的已退休 PID。成功响应是四个
u32 的 16 字节快照：`revision=1, size=16, occupied, capacity=16`，且
`occupied <= capacity`。其余无关报头字段和 flags 必须为零，沿用原错误域。

仅内核认证的 bootstrap controller 会话可以查询或回收。回收的调用方必须
已完成该 PID 的成功 wait，或持有明确的“从未 start 且 kernel abort 成功”
loader 回执；未知 abort/wait 不满足前提。服务不凭客户端自填 PID 授予 controller
身份。只清除对应撤销表记录，不复活连接或复用旧 PID，不增加地址权限。

调用方以 operation 21 的只读查询发现此独立扩展，不改变 capabilities
revision 1，也不扩展 P1-H 的 revision 2。旧服务 unsupported/未知结果时，
浏览器拒绝声称已建立可持续回收的隔离会话。实现须同步 shared ABI、service、
client、SDK manifest 与实际生命周期证据；细节见
[Net2 P1-F 认领](net_service_v2.md#p1-f-peer-policy-认领未实施资格)。

## P1-C / P1-D catalog 与发行启动协作认领（2026-11-28）

本节保留原 C/D 协作布局。C 的 PCQ1、capsule v3 与 PPR12/13 已随实现进入
上方服务命名空间，限定资格见 [catalog 契约](pumpkin_catalog_authority.md) 与
[23 场实际 guest 记录](../reports/p1c_catalog_authority/guest_report.json)。
XYPMSUP1 的冻结共享头先随 C 交付；D 的发行控制器与正式签名安装资格仍须
由独立 D PR 交付。没有新增 syscall，也不占用 P1-H/K/F 的编号。

| 接口 | 版本、布局及责任 | 准入、生命周期与兼容 |
| --- | --- | --- |
| Pumpkin PCQ1 启动只读查询 | C；magic `0x31514350`，version1，request40/reply784 字节；authority binding64、catalog728、root168 字节，最多4根 | 新连接核验两端 kernel peer、daemon PID、realm、sequence、绝对期限与保留字段；状态0/1/2为ok/denied/unavailable。每次 admission重新查询，交换至多5秒；无法确认时拒绝，关闭连接且不重放。查询不授予 publisher 角色。 |
| 公共 GNU dynamic capsule v3 | C；显式版本3加入完整64字节 authority binding；固定160字节 prefix和旧保留字段约束不变 | native ABI身份使用 `xos-glibc-dynamic-capsule-v3` domain并绑定catalog头。bootstrap、rtld/libc、native archive及头必须匹配重建；不能以旧v2产物冒充v3。检查owner/current/target实际artifact；既已批准的grant-to-commit可以完成，无即时全树终止承诺。 |
| PPR1 operation12 `publisher_checkpoint` | C基础、D调用；原request1592/reply1560字节及既有1–11编号保持 | 只读当前registrar或已被daemon明确委派的真实publisher session；不写revision。普通公开checkpoint不证明发布权限；未知结果不重放。 |
| PPR1 operation13 `activate_generation` | C；沿用现有expected三epoch与index字段 | 仅真实registrar选择已批准且未撤销根；单次受保护CAS增加catalog epoch，不能增加新根或降低仓库checkpoint。失败/未知按既有PPR状态返回。 |
| XYPMSUP1 publisher bootstrap | D，轻量共享头先随C foundation；magic `0x315055534d505958`，精确96字节；phase1/2/3/4为offer/broker/connected/delegated | 按真实kernel parent及broker对端绑定双向通道；reserved为零，长度和phase必须精确。名称和自报PID不授予角色；父ACK后仍须向实际daemon执行PPR12角色证明。拒绝、超时和失联关闭bootstrap，不自动提升权限。 |

C 的实现与定向证据随本次交付，D 的发行验收独立。C的后代授权验收使用真实公共GNU
posix_spawn链及same-PID exec；当前shared GNU fork的ENOSYS边界与P1-K2
组合计划保持独立，不能用本登记宣称fork已经可用。
协调记录见 [b6c1097c](../work_log/b6c1097c_p1_cd_protocol_claims.md)。

## P1-H grant holder release 分配（2026-11-28）

sys88 `ipc_v1_action` **24** `grant_release` 和 feature **bit 5**（mask `0x20`）
由 P1-H 负责，状态 `allocated`。现有 action 23 `grant_close` 的 manage 权限与
全局 revoke 语义保持；不得用全局销毁模拟非管理 holder 的引用释放。

action 24 使用既有 40-byte `ipc_v1_object_close` 请求：version 1、size 40、
flags 0、调用者持有的 grant handle、两个 u64 reserved 均零。操作不需要 manage，
只释放调用者该 handle 及调用者对同一 grant 的所有映射，其他 holder 的 handle
和映射保持有效。全部本地映射的 pin、VM continuation、region capacity 先预检，
busy/state/resources 或无效请求不允许部分 unmap/释放；复用现有 invalid_handle、
invalid_argument、unsupported 等错误。最后引用释放后才销毁底页；原 owner 和
budget_mask/树预算归属不因新增/减少 holder 被转移或提前返还 credit。

`query_features` 新增 opt-in flag bit 1（mask `0x2`）：flags 0/1 继续返回原
known/supported mask `0x1f`，flags 2/3 才返回 `0x3f`，原 bit 0 的 direct-switch
counter 语义不变。旧内核拒绝 flag 2 为 invalid_argument，对未知 action 返回
unsupported。SDK 第三个 `include_grant_release` 参数默认 false；Net2 使用
显式 `(false, true)` 查询，只有 bulk_grant 与 grant_release 都可用才发布页能力。
通用机制的[契约](ipc_grant_release.md)与[实际客体证据](../reports/ipc_grant_release_20261128/README.md)
记录九组场景三轮：quota、foreign handle、请求形状、pin/region 失败原子性、
owner/holder 先释放或退出及原预算归属，资源逐次精确恢复。Net2 producer/libc
consumer 的组合资格由 P1-H 独立报告，不从这份原生机制证据推导。

F07 实现核对补充：base `8165dce04fdf425566a6100fbd8fc2df49624188` 的共享头、SDK
和上述登记已包含 action24，但该基线 `tasks.cpp` 缺少 release dispatch/preflight，
且 query 未保持 legacy mask。本次按既有登记修复实现与 opt-in 查询；没有分配新号、
feature 或布局。[统一 VMA 契约](virtual_memory_areas.md)与
[工作记录 c24b430b](../work_log/c24b430b_firmware_ram_allocation_and_unified_virtual_memo.md)
区分当前 host 检查和待组合 guest 门禁，不复用历史报告为当前源码通过证明。

## P1-K3 online library profile 分配与受限资格（2026-11-28）

本节状态为 `allocated`，仅独立构建、独立身份的 online profile 完成了
[记录的真实目标资格](../reports/p1_k3_online_libraries_20261128/README.md)：
native system `94674a7e28151485`、冻结源码 `86d39b31`、匹配的 GNU runtime
和 unwinder，在七次冷启动中通过 16 项用例。该组合使用 v2 capsule domain；
不能把它重新绑定为后来的默认主线 v3 capsule 资格。现有 fixed-startup
profile 的显式拒绝保持，下述格式没有新增 syscall，详细边界见
[online_libraries_v1.md](online_libraries_v1.md)。

| 格式 / 接口 | 认领与兼容 |
| --- | --- |
| dynamic generation version 2 | 保持 128-byte header 和 512-byte object；header offset 28 的 u32 在 v2 明确命名为 `online_mask`，v1 的同位置 `reserved0` 仍强制为零。mask 只能选择 index >= 3 的 library，非零且无越界位；startup 图不得依赖 online library，额外 library 必须从声明的 online 根可达，所有图继续无环、受数量/字节/映射预算及完整同-pin 身份/版本检查约束。旧 parser 拒绝 v2。 |
| private GNU entry version 4 | 原 `xos_rtld_pin_plan` 尾部新增四个 u32 `online_version, online_mask, isolated_mask, online_reserved`，已有保留字段仍为零；扩展为零时保持 fixed-startup 语义。online_version=1 才可保留被批准的 online pins；isolated_mask 必须是 online_mask 子集。新 entry 版本隔离布局变化，旧 entry 不能被新结构误读。 |
| explicit online shared-runtime profile | 正常 GNU dlfcn/rtld 负责依赖引用、符号版本、构造/析构和 TLS unload interlock；底层仅能映射批准且保持的不可变 pin。native ABI 摘要区分新 profile；默认 builder 不启用。受支持的公共 flags 为 RTLD_NOW/RTLD_LOCAL 和显式 RTLD_NOLOAD，其他 flag 先拒绝。 |

命名空间有界为 base 和同时至多一个独立 namespace。独立 namespace 只允许
无 TLS、其完整依赖也属于 isolated 集合的库；禁止复制 libc/rtld/线程运行库。
base namespace 的 online TLS 仅允许 dynamic TLS model，禁止运行中要求给所有
既有线程补静态 TLS 的对象。真实并发线程使用可扩展且显式清理的 GNU DTV；
旧 fixed-closure 的保留区 DTV 路径不被错误 realloc/free。

online pins 是原批准闭包的有界、进程范围 authority，必须在初始完整预检时
取得且以相同开放描述转移；运行期不能用路径搜索、相邻 manifest 或环境变量
加入新对象。mapping/refcount/namespace 随 GNU unload 回收；批准 pin 在整个
进程内保留，供同一不可变实例重新加载，直到进程退出由 Files 生命周期回收。
因此一次 dlclose 不宣称释放 approval pin credit；报告必须分别观察 mapping、
TLS destructor 留存及最终进程资源回收。父/子或其他进程不由该格式获新权限。

初始 Files 会话进入 libc 后，online I/O 必须通过同一串行化会话、原失败闩和
每次调用的单一绝对期限，不重放未知结果；不得继续使用已经移交的早期序号。
新/缺失/错误版本对象、namespace 越界及被拒绝 TLS model 都应在使用前失败。
真实目标须覆盖并发调用、TLS destructor 阻止过早 unload、最后引用/依赖释放、
保持 pin 后路径变化、失败清理，以及原 fixed profile 仍明确拒绝。

## IPC v1 接收同意与本地引用释放（2026-11-29）

安全修复分配 sys88 action **25** `delegation_authorize`、**26** `handle_release`，
feature **bit 6** `delegation_consent` 和 query-only arg3 **bit 2**（值 `4`）。
负责人为 IPC delegation 修复分支，状态 `allocated`；定向宿主/客体验收另记，
不能由编号或运行时 feature 位推导 SDK 已通过客体资格。整合负责人已协调，
desktop/name-channel 工作不使用这些编号。

action25 使用新的 88-byte 固定结构，接收者授权或条件结束一张单次许可，
完成回执返回已收到的引用，供协议失败时独立回收；
action26 使用新的 48-byte 固定结构，只释放调用者的 endpoint、notification、
wait-set 引用，不要求 manage。grant 继续使用 action24 的映射/pin preflight。
旧 action/结构/flags 不复用。跨进程 delegate 无接收同意返回 `denied`，这是
防止向其他进程配额注入的明确安全收紧；self delegation 保持原权限和配额检查。

query flags0/1 保持 `0x1f`，flags2/3 保持 `0x3f`，flags4–7 返回 `0x7f`；
bit0 仍独立控制直切计数。新 SDK 第四参数 opt-in 默认为 false。
权限、并发、代际、撤回和调用方迁移见
[IPC delegation consent](ipc_delegation_consent.md)。

## 分配流程

1. 使用者先提供最小缺口/探针，说明是否能复用现有SDK/IPC；Qt具体边界见qt_platform.md。
2. 在独立PR登记symbol/op、编号、角色、用途、状态、协议版本、文件占用与关联实现PR。
   先合入claimed登记，再并行实施；未合入分支的本地登记不视为全项目已同步。
3. 同一号段内仍逐号登记，不把整段交给多个agent自由取next。临时放弃保留记录或明确撤销；
   已发布/已验身份不直接回收，变更按兼容契约记录，不静默复用。
4. 实现PR同步共享头、dispatch、SDK/服务/client、两类manifest、错误/生命周期与定向探针。
   分配状态allocated与验收状态分开，未通过不写supported。执行tests/docs_consistency.py
   和tests/abi_doc_consistency.py；前者也核保留段无占用。Git无文本冲突不代表ABI无语义冲突。
5. 公共分发/头/SDK生成器由登记负责人整合；其他移植PR只在所声明文件范围工作。

当前登记已随 PR #5 合入 main；PR #8 复用现有 ABI，没有新增分配。原始编号/迁移证据见history/delivery_audit.md与
history/boot_display.md。没有预先给Qt保留专属syscall或通用内核对象类型。

## F05 资源容量查询扩展

sys21 mode 0 保持原 16 字节 supervisor 统计；显式 mode 1 使用
`src/shared/include/xos/resource_limits.h` 的 64 字节版本化系统上限与调用者
资源快照。无新 syscall 编号、无他人进程查询权限。见
[资源容量契约](resource_capacity.md)。

## F20 服务端资源观测认领（2026-12-01）

默认状态为 **claimed**，已分配接口在表中单独标记。三条实现分别交付，旧接口和
权限保持。Net2 首批复用已有 operation 1，暂不认领新操作。每份快照只说明本
提供者自己的采样时刻，不能合并为跨服务的原子读或容量预留。

| 接口 | 责任与传输 | 授权及兼容 |
|---|---|---|
| Files wire v2 operation **33** `resource_snapshot` | **allocated**。Files 服务及原生 file client。标准 4096-byte request / response、原 request ID，成功时 `length=80`，快照位于 `response.data`。 | 仅 Files 启动时内核已绑定的 bootstrap 请求／响应对，按现有私有 Files broker 的双端点匹配方式核验。普通 Files 客户端、派生会话和自报 PID 不授权。旧服务返回现有 `invalid`。 |
| sys88 action **27** `resource_snapshot`（allocated） | IPC v1 内核和原生 IPC SDK。arg2 为对齐的 96-byte in/out，arg3 为零。 | 仅内核认证的 bootstrap supervisor。先检查主体，再接触缓冲区。旧内核返回 `unsupported`，不复用 feature 位或 query flag。 |
| Mobius owner control operation **6** `resource_snapshot` （allocated） | Mobius 窗口控制服务和 owner client。保留 56-byte request；成功为独立 96-byte response，拒绝仍为旧 32-byte response。 | 仅经 sys81 配对与 sys90 映像代次验证的 owner，launcher 和窗口应用无权。旧服务返回现有 `invalid`；老操作的响应始终为 32 字节。 |

每个 `used/capacity` 对为两个 u32，按实际生产表的计数及额度定义。
字段按下述顺序排列。版本 1 的保留字段、未使用请求字段均为零。

- **Files 80 字节**。u32 version/size、u64 采样单调纳秒。依次为已识别 Files
  会话、会话句柄总数、open descriptions、FAT file objects 四组计数。随后
  u32 关闭待回收的 descriptions 数、u32 有 pin 的 file objects 数、u32 状态
  flags、u32 保留，再跟 u64 卷总字节及 u64 卷可用字节。flags bit0 表示两项卷
  值有效，bit1 已挂载，bit2 处于恢复失败。卷数据只能用已有可用观测，缺失时
  bit0 清零且两值为零，不扫描整卷来答复。请求仅使用 header 和 request ID，
  其它字段与载荷清零。响应不含路径、客户端 PID 或句柄值。
- **IPC 96 字节**。既有 16-byte IPC header，u64 采样单调纳秒，依次为 endpoint、
  notification、wait-set、grant、grant mapping 和 pending-call 六组计数。
  随后为保留 u64，末尾四个 u32 分别为已排队调用、已递送待回复调用、grant backing pages 和
  mapping pages（按映射计数）。仅输入 header，其余必须为零。普通查询权限
  不可满足该新动作。扫描在现有 IPC 串行边界内执行，准备完整 copyout 后才
  写入。该查询需要内核提供现有用户态查询缺失的全局池占用，且只传聚合数字，
  无用户态遍历其他进程对象或后台日志副作用。
- **Mobius 96 字节**。以原 32-byte owner control response 字段开头，成功时 size
  为 96、result 和 reserved 清零，随后 u64 采样单调纳秒、依次为 admission grants、
  attached grants、established sessions、windows、drawables、pending inputs 六组
  计数，末尾 u64 保留。请求中仅 version、size、operation、sequence 非零。
  新 owner 在建立响应方向 sys81 channel 时显式选择至少 96-byte message capacity，
  原请求方向仍可保持 56 字节。复用通道既有容量字段，旧服务在较大通道上仍可
  返回 32-byte 响应。保留原 reply deadline、序号和失败关闭语义；未获授权的
  launcher 无成功载荷。

各实现须对缺失提供者、权限拒绝和真实零占用作出区分，保留旧 ABI 测试；
至少验收容量触顶时的观察和释放后的恢复。全机使用量与进程树配额仍独立。

## F23 Net2 普通会话容量认领（2026-12-02）

本线沿用 Net2 v2 operation、wire 和认证通道，计划把普通会话目录扩至 8，保留
1 个 controller 槽、每会话 2 个连接及全局 8 个连接。v1 readiness page 仍是
128 字节、两个 record，不新增 operation、syscall、能力位或内核 ABI。旧 C++
客户端要求 configuration 中的未退休 DNS ticket 计数不超过 4；服务端必须
将真实未退休 ticket（含已完成或超时但尚未消费者）准入限制为 4，不能截断
计数。新增会话和 page 仍受现有 IPC handle、grant、映射与 endpoint 全局配额
约束，失败使用原有 resources 错误。该条为本线认领，不声明实现或资格；与
IPC handle profile 线独立，能力不足时不依赖它的新 action。

## F23 Files 全局对象容量配置认领（2026-12-02）

本线复用已有资源 profile 宏 `XOS_FILE_OBJECT_CAPACITY`、manifest 的
`file_objects_system` 和 FatFs `FF_FS_LOCK`，拟允许构建时独立选择该全局额度。
默认与省略选择时的历史 FD 派生行为保持不变；显式验收档为 FD256、Files
每会话句柄288、全局对象与 FatFs 锁512。双 SDK 使用同一 Files 服务时须核验
各自 manifest 和生成头，并对服务句柄及全局对象额度达成一致。无新 syscall、
operation、wire 字段、能力位或内核 ABI。该记录为范围认领，不声明实现或验收。

## F23 Files 全局打开描述配置（2026-12-06）

`XOS_FILE_DESCRIPTION_CAPACITY` / `--files-description-capacity` 仅选择服务构建预算，
范围32–2048，默认继续FD×4。沿用 manifest 的 `file_descriptions_system`、Files v2
已有打开描述索引、引用生命周期、`full` 错误和 op33 观测布局；不增加 syscall、
operation、wire 字段或能力位。系统、SDK生成头和共享服务配置须绑定一致。
四/五宏旧profile只在字节匹配且描述额度仍为历史FD×4时兼容。新1280配置的生产
服务host和目标对象编译不代表guest资格，见[容量契约](resource_capacity.md)。

## F28 Net2 static link status（2026-12-06）

Net2 operation **22** `link_status` 已分配，复用 v2 认证会话、sequence 与绝对
deadline。请求无 payload/object/flags/address/port/transport；成功 payload 为
32 字节：u32 revision=1/state，u64 epoch/changed_at，u32 conflicts/reserved=0。
state 为 down=0/probing=1/ready=2/conflict=3。该查询无副作用，不授予连接或
设备权限；旧服务与 DHCP profile 返回现有 unsupported。capabilities 原有
flags=0/1/2 和 revision1/2/3 均保持。详见[契约](network_link_recovery.md)。

## F11 通用执行域 v1（2026-12-06）

sys128 `sys_execution_domain` 已分配；布局 #556 先行合入，实现随后交付。
request96、information64、event128 bytes；operations 0..6 为query/bind/confirm/
receive/copy/complete/revoke。绑定直接拥有的单线程building子目标与活代理；
内核只捕获寄存器、受限复制与恢复，不解释Linux号码。
[执行域契约](mwh_execution_domain.md)与[运行记录](../work_log/c827e49a_mwh_f11_runtime.md)
区分实际静态探针资格、旧内核拒绝及后续完整Linux运行环境。
129–65535继续未分配。

## F29 PCM output service v1（2026-12-06）

用户态服务 `xos-pcm` 使用已有 endpoint IPC 与设备授权，不新增 syscall。
冻结 64-byte header、3840-byte payload、72-byte snapshot；operation 1–7 为
information/write/status/drain/cancel/close/stop，错误 -301..-308 见
[PCM 契约](pcm_service_v1.md)。服务端与客户端双向核验 endpoint peer，连接代际
由服务产生；4 个普通客户端各有 2048-frame ring，另保留 controller slot。
48 kHz stereo S16LE 固定格式；取消只撤回尚未提交的数据，设备消费独立记账，
不自动重放未知完成状态的写入。旧 `xos-audio` wire 与 PC Speaker 能力不变。

## F12 执行域受控内存扩展认领

sys128 query flags=1（features bit1）及operations 7 page_map、8 page_protect、
9 page_remove、10 thread_pointer已由MWH F12实现并经#613/#628限定客体验收。
原query flags=0、操作0..6和全部wire尺寸保持；仅暂停目标的指定broker和有效token可用。
详见[受控页契约](mwh_runtime_memory.md)及其动态消费者资格边界。

## F13-A 执行域多上下文认领

sys128 operations **11–15**由MWH F13-A认领：query_contexts/context_prepare/
context_start/context_abort/context_finish；bind flags=1显式选择多上下文额度，length为
包括主线程的1..128上限。状态implemented，限定资格见#631及其工作记录。原query0/flags1与
operations0–10、96-byte request和128-byte event保持；新op11输出独立96-byte
information_contexts v2，feature bit2；context_seed为40-byte v1。权限、逐线程槽、
回滚、SMP与验收见[契约](mwh_execution_contexts.md)。

## F13-B 受控上下文字等待认领

sys128 operations **16–20**由MWH F13-B认领：query_waits/context_park/context_wake/
word_atomic/wait_activity。状态implemented，op16独立查询发布feature bit3；限定证据
见#634及其[运行记录](../work_log/9ad81e72_mwh_context_wait_runtime.md)。op16独立
输出v3/112字节information_waits，op17读取v1/64字节wait_seed；旧query与op11的
长度/features及request96/event128保持。word_atomic为通用u32 load/exchange/CAS，
park使用不透明恢复值及独立绝对期限；Linux futex/clone/robust策略由用户态实现。
权限、等待与VM身份、撤销/回收及验收见[契约](mwh_context_waits.md)。

## F13-C1 受控上下文现场认领

sys128 operations **21–23**由MWH F13-C1认领：query_frames/context_snapshot/
context_restore。状态implemented，限定资格见#637及
[运行回执](../reports/mwh_context_frames/README.md)；独立op21输出v4/128字节information_frames，
feature bit4；op22/23使用v1/768字节、16字节对齐的显式x86-64用户现场，
包含身份、通用寄存器/FS与规范化FXSAVE64。旧query/op11/op16严格布局和features
保持。主体、验证、单次恢复与回滚见[契约](mwh_context_frames.md)。

## F13-C3 受控上下文异步捕获认领

sys128 operations **24–26** 认领为 query_interrupts、context_interrupt、
receive_interrupts。查询使用独立 v5/144 字节回执，新增 feature bit5。
接收使用独立 v2/144 字节事件，区分 syscall、运行现场和被中断的字等待。
已有查询、事件及请求保留原格式。见[异步捕获契约](mwh_context_interrupts.md)。

## F13-C6 受控上下文的可中断期限等待

sys128 operations **27–28** 认领为 query_deadlines 和 context_delay。
查询增加独立 v6/160 字节回执和 feature bit6。op28 以现有 request96
提交绝对单调期限和到期返回值，op26 为这类等待增加 kind=3 的捕获。
原查询与既有操作长度、编号保持。见[期限等待契约](mwh_context_deadlines.md)。

## F13-C8 受控字更新与双队列唤醒

sys128 operations **29–30** 认领为 query_updates 和 word_update_wake。
op29 独立返回 v7/176 字节回执，新增 feature bit7。op30 以 request96 指向
v1/48 字节 update_seed，在一次比较交换成功后按序唤醒至多两个受控队列。
权限、错误与兼容方案见[契约](mwh_word_updates.md)。

## F14-I 执行域的共享页

sys128 operations **31–34** 由 F14-I 认领为 query_shared_pages、
backing_create、page_share、backing_release。op31 返回独立 v8/192 字节
information_shared_pages，feature bit8 为共享页，bit9 为私有页初始 NONE。
op7 flags=1 专用于请求 value=0 的初始 NONE 页。原 flags=0 语义保持。
op32–34 沿用 request96。
同一绑定内的源页和映射独立持有引用，映射权限上限为 R 或 RW，始终 NX。
op8/9 增加本绑定共享视图。见[共享页契约](mwh_shared_pages.md)。
## F13-D1 受控进程与单次等待

2026-12-27 为受控进程组登记 sys128 **35–37**。旧查询、操作及 request96
保持兼容。op35 `query_processes` 使用独立 v9/208 字节回执，在 v8 基础上
追加 feature bit10、`clone_batch_pages:u32=16`、`status_bytes:u32=48`、
`reserved:u64=0`。调用方须先核验整个回执。

op1 flags=2 `bind_process_child` 与 length=0 用于同一 controller 为同一 broker
预留空白子目标，确认后仅允许由 op36 或经过 v11 协商的 op41 启动。op36 `process_clone` 以父 binding
及已交付的 syscall token、value=子 binding 分批复制单主上下文的私有页与现场。
返回 -8 表示需用原 token 继续，成功返回子原生 PID 并保留父 token，子返回值为
零。发布时转移真实亲子及完成记录归属，遵守同一预算并拒绝原生特权继承。
op37 `process_wait` 以父 binding、token、target_pid 和 buffer/length=48
单次领取已有 `process_status`，未完成返回 -8，复制失败不消费结果。
共享映射、多活上下文、身份不符和普通 start 均拒绝。失败、撤销与退出必须完整
回收预留和复制中的对象。Linux PID、FD、fork 及 wait4 语义属于用户态消费者。
回滚先停止相应消费者，再替换内核及 SDK。

## F13-D3 受控进程映像替换

2026-12-27 预留 sys128 **38–39**，沿用 request96 与 x86-64 profile。
op38 `query_images` 独立返回 v10/224 字节，在 v9 基础上增加 feature bit11，
追加 `entry_bytes:u32=24`、`stage_flags:u32=4`、`reserved:u64=0`。
旧查询、操作及其精确长度保持原义。仅在新查询完整通过后启用。

op1 flags=3 继续拒绝已有标志的非法组合。独立使用 flags=4 `bind_image`、
length=0 为同一控制者构建的受限、无原生授权及
无标准流的未启动目标预留新映像。确认后只允许替换，禁止作为普通进程启动。
op39 `process_replace` 由同一 broker 使用单主上下文已交付的系统调用
binding 与 token，value 为同一控制者、同一 broker 和同一预算下已确认的
新映像 binding。buffer/length 指向 24 字节 `process_entry`。预检通过后
原子替换用户映像、入口现场和映像代次，保持 PID、TID、亲子、完成槽与原绑定。
成功消费 token 并释放暂存对象，失败保持旧映像与 token，遵守原撤销和超时规则。
ELF、参数、描述符及信号策略由用户态实现。回滚先关闭新消费者再更换 SDK 和内核。

## F13-D4 受控进程页视图

已在 x86-64 实现。[逐批撤销](../work_log/95e9d096_mwh_controlled_process_views.md)和
[glibc 子进程启动](../work_log/18682eff_mwh_linux_glibc_posix_spawn.md)分别覆盖内核与代理。

x86-64 sys128 沿用 request96 和已有操作，op40 `query_process_views` 返回
独立 v11/240 字节回执，第二参数为 16 字节对齐的输出。v10 之后追加 feature
bit12、`view_batch_pages:u32=16`、`stack_alignment:u32=16` 和
`reserved:u64=0`。完整核验成功后才可启用。

op41 `process_view` 沿用 op36 的身份、单主上下文、同预算及亲子发布规则。
binding、token 指向已交付的父系统调用，value 为同一控制者及代理的已确认
空白子绑定，address 为 16 字节对齐的子栈顶，入栈区须在可写用户映射内。
每批最多 16 页，保持原页权限并分别持有页引用。多批继续须保持操作、父子
身份、栈地址和 token 一致。未完成返回 −8，发布成功返回子 PID，子从新栈
返回零，父 token 留给代理。权限、页面引用、预算、失败与撤销回收由内核管理。
父进程用户态何时继续执行、文件动作及出错处理由代理决定。旧版回执及 op36
私有复制语义保持。回滚先停用该消费者，再替换 SDK 和内核。op42 以上未分配。

## AArch64 virt 原生 profile

本次使用现有分配。EL0 通过 `svc #0` 进入 EL1，x8 为 syscall 号，x0、x1、x2
为三个 64 位参数，返回时 x0 为结果或有符号负错误。用户入口 x0 指向启动记录，
SP 为 16 字节对齐，TLS 使用 TPIDR_EL0。ELF64 little endian 的 machine 为 183。
沿用现有指针宽度、用户区间、进程与 IPC 消息布局及权限语义。架构专属接口须按
profile 显式检查支持范围。原有 x86-64 ABI、编号和二进制解释保持各自定义。
固件的启动选择记录只在 ESP 与加载器之间使用，详见[引导管理](../boot_manager.md)。

### virt 启动设备与控制台

沿用 sys112 v1 op12 的无参数密封授予。virt 上增加一个内核在启动时构造、固定映像代次
的串口服务身份，只能取得 PL011 的 query 和单个 4 KiB MMIO 页，禁止 DMA 和转授。
平台内部以 65536 表示该非 PCI 资源，virt 禁止从普通 grant 请求解析该值。其 stdin 读取
待发送字节，stdout 写入已接收字节。只有该服务能访问反向通道，退出关闭通道并撤销映射。
其余进程的标准流沿用现有方向、权限与输入租约。Files 身份独立，只能通过构建时选定的
可信 virtio-blk 配置访问 00:02.0（instance 17），默认禁用 DMA。两者使用既有
device_request 与 device_output，无用户可选的地址或权利字段。详见
[virt 设备契约](aarch64_virt.md)。

### Apple Virtualization AArch64 启动身份

`apple_vz_aarch64_v1` 复用上述 EL0 约定和 sys112 v1 op12。初始 console、Files
各领取经验证的单个 PCI function，独占 QUERY、MMIO 和 DMA，禁止转授。控制台走现有
反向标准流。EFI 在 v1 交接页偏移 1600 放置 32 字节私有设备与时钟记录。字段、
兼容和回退见 [Apple 平台交接](apple_virtualization.md#12-apple-机器交接与授权分配)。

#### Apple VZ 私有启动拓扑

已分配 Apple 交接页偏移 1632 起的 136 字节，按顺序为 u32 数量、u32 保留零、
十六项 u64 MPIDR 亲和标识，首项为启动 CPU 0。仅限配套 Apple EFI 和内核。
公共 boot_info、syscall 与 XEW1 版本沿用现有定义。

#### XEW 顺序请求通道

Apple 构建包含一个可选的初始用户态 XEW 服务。仅存在唯一 modern Virtio socket
时创建，op12 按固定首代身份授予该设备 QUERY | MMIO | DMA。与 Files 和 console
分离，无普通 grant 或转授。服务使用单独的普通 Files 会话、一级子进程创建额度、
既有管道和 wait，无 supervisor 权限。原 syscall、用户映像和启动参数布局不变。
`XEW1` 消息仅限宿主与服务之间，见 [XEW 通道](apple_virtualization.md#13-命令通道)。
单次启动与常驻启动均为同一连接顺序请求，常驻时第一帧为 ping。guest 在 exec 后
先同步 Files 再交付程序结果。macOS 本机控制接口和退出记录独立于 guest ABI。

#### XEW 常驻控制台

[XEW1 常驻终端](apple_virtualization.md#15-常驻控制台)已分配请求 7 `open_console` 和结果 8 `busy`。请求体为空，成功回复无输出。
宿主和客体使用配对构建。通过 Apple 命令启动拓扑中的两条私有 sys81 v1 通道，
Xsh 在提示符交还控制权后，agent 才执行程序、交换文件或确认停机。agent 保持普通
Files 会话与一级创建额度。控制台字节走已有 Virtio console，控制通道不传输终端内容。

#### XEW 有界标准输入

[XEW1 标准输入](apple_virtualization.md#16-命令标准输入)已分配请求 8 `exec_stdin`，仅在 query 返回 `stdin` 能力后发送。
请求体为小端 u32 参数区字节数、完整的请求 3 参数区、剩余原始输入字节。
输入至多 61440 字节，整个请求体至多 65536 字节。原请求 3 保留直接 EOF 语义。
两者同用现有管道、普通子进程身份和 wait 回复，保留超时与同步处理。
回退时继续使用请求 3。验收覆盖真实管道背压、EOF、提前关闭、字节边界和旧客体。

### Apple VZ 空闲页借用

已分配 sys112 v1 op13 memory_claim、14 lend_extent、15 return_extent，沿用
64 字节请求和 56 字节输出，均无输入。13 为初始 XEW agent 的独占设备授权，
14 和 15 需要对应的有效授权 token。14 仅借出未映射到用户的空闲 1 MiB
对齐物理段，offset 为物理地址，length 为字节数。15 只归还最后借出的段。
已分配 XEW1 op9 memory，常驻控制器内部请求为小端 u32 目标借出页数，
回执三个小端 u32 依次为实际借出、操作前和操作后空闲页数。

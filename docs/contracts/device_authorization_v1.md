# 设备授权原语 v1

2026-11-12 原始基线状态为 **IMPLEMENTED_UNVERIFIED / GUEST_NOT_RUN**。本契约完成
[network_device_v1_proposal.md](network_device_v1_proposal.md) 的 C20 论证与 ABI 登记，
冻结接口、编号、权利与错误数值；本轮实现授权表、MMIO、DMA、IRQ 与终止后端，
以及受限的用户态 VirtIO-net 纵切。用户明确授权将完成实现与客体验收分开交付；
不修改旧段 1a 记录，不把宿主验证称为 guest 通过。对照 [abi_registry](abi_registry.md)，遵循宪法 C20/C21/C22/C25/C28/C29 与
[时间域契约](time_domains.md)。

后续验证按操作和平台记录。PC 的启动清单见[§12](#12-pci-启动清单)，
网络和 PCM 生命周期见[驱动管理器记录](../work_log/249a3b3f_driver_manager_m1_xsh_pcm.md)。

## 1. C20 论证：为什么必须新增此内核机制

- **现有机制为何不足**：`sys_display`/`sys_display_present`（65/66）是显示单设备的
  定向接口，不提供通用 MMIO 窗口、IRQ 路由或 DMA 对象；`sys_process_grant`（28）仅为
  spawn 语义，不能授予活体进程设备权利；PCI 发现（`platform/pc/pci.cpp`）只做内核侧
  枚举与校验，没有面向用户态驱动的授予出口。缺少授权原语时，virtio_gpu+display、
  ata、ps2 三个 C28 存量驱动（[0088](../work_log/0088_kernel_driver_c28_debt_register.md)
  共 495 行）无法迁出内核，网络驱动线亦无落点。
- **调用主体与授权依据**：调用者是经内核认证的驱动服务进程或真实 bootstrap
  supervisor；授权只由设备授权者经受保护子进程对象或另行登记的运行期授权操作作出
  （C22：名称、路径、自报 PID 不授权）。grant 绑定设备实例、进程生命周期身份与
  不可回绕代际；token 跨进程无效。
- **资源与生命周期**：内核只提供通用机制——授权表、映射、IRQ 路由、DMA 页池与
  撤销（C28 边界）；设备协议、队列、恢复策略全部留在用户态驱动服务。对象随
  grant 关闭、进程退出、exec、撤销、故障进入统一终止序列（见 §5）。
- **失败行为**：所有拒绝返回冻结错误值；副作用前失败；完成态 UNKNOWN 不伪称
  未发生（C25）。
- **架构假设（v1 非目标）**：单核 x86-64；设备独占单驱动 owner；单 IRQ route；
  有限对象数。不宣称支持：共享 IRQ、热插拔、SMP、无受信硬件隔离下的不可信驱动。
  PIO 不在本契约范围——端口 I/O 授权属 `sys82` 线（pio_grant 契约，另线登记）；
  本契约的 IRQ 操作是该线 IRQ4 绑定的依赖项。

## 2. 接口冻结

### 2.1 入口

新增单一多路入口（认领号见 §6）：

```
i64 sys_device(u64 request_address);   // request_address: 调用者64字节请求结构的虚拟地址
```

内核先整体快照请求结构再逐项校验；输入结构的任何修改在快照后无效。输出经请求内
`output_address/output_length` 指定的调用者缓冲返回，先完整验证再一次性 copyout，
副作用之前短缓冲即失败；pin 失败返回 FAULT，完成后释放。

### 2.2 请求结构（64 字节，小端，8 字节对齐，冻结）

| 偏移 | 字段 | 约束 |
|---:|---|---|
| 0 | u32 version | 1；未知拒绝 |
| 4 | u32 size | 64；其他拒绝 |
| 8 | u32 operation | 见 §2.3；未知拒绝 |
| 12 | u32 flags | v1 必须 0；另定义前拒绝非零 |
| 16 | u64 object_token | 操作对象；未用为 0 |
| 24 | u64 input_address | 输入子结构 VA；未用为 0 |
| 32 | u32 input_length | 精确子结构大小；未用为 0 |
| 36 | u32 output_length | 精确容量；未用为 0 |
| 40 | u64 output_address | 输出子结构 VA；未用为 0 |
| 48 | u64 deadline_ns | 仅 IRQ_WAIT：系统单调绝对期限；0 为非阻塞（C29） |
| 56 | u64 reserved | 必须 0 |

### 2.3 操作编码（冻结）

| 值 | 操作 | 所需权利/主体 | 最小输入 → 输出 |
|---:|---|---|---|
| 1 | GRANT | 设备授权者 | 受保护进程对象、设备实例、rights 子集 → `token,generation,rights` |
| 2 | QUERY | grant + QUERY | grant token → 有限资源描述符（索引、长度、权限、属性）；不开放任意 PCI 扫描 |
| 3 | MAP | grant + MMIO_MAP | token、资源索引、页对齐 offset/length、请求权限 → `映射地址,映射token`；页粒度会暴露其他设备/敏感寄存器时拒绝 |
| 4 | UNMAP | 映射 owner | 映射 token；同步 TLB，token 失效 |
| 5 | DMA_ALLOC | grant + DMA | token、长度、对齐、设备方向 → `DMA token,用户VA,设备可见地址,实际长度`；仅内核分配并固定、计入配额的页可作 DMA 对象 |
| 6 | DMA_RELEASE | DMA owner | DMA token；须先满足 §5 终止序 |
| 7 | IRQ_BIND | grant + IRQ | token、IRQ 资源索引 → `事件token,序号` |
| 8 | IRQ_WAIT | 事件 owner | 上次确认序号；deadline_ns 来自请求头 → 结果码+序号；检查与睡眠原子化，序号防丢唤醒 |
| 9 | IRQ_ACK | 事件 owner | 对应序号；校验 owner/代际/序号，重复与过期拒绝 |
| 10 | REVOKE | 设备授权者 | grant token；停止新操作、唤醒 WAIT、进入 §5 终止序 |
| 11 | CLOSE | owner | 关闭自身 grant；语义同 REVOKE |
| 12 | BOOTSTRAP_CLAIM | 启动 Files 或平台控制台身份 | 无输入、object_token=0 → 各自封存设备的 `token,generation,rights`；见 §10 |
| 13 | MEMORY_CLAIM | Apple VZ 初始 XEW agent | 无输入、零 token，输出封存的内存设备授权 |
| 14 | LEND_EXTENT | 同一身份及有效内存设备授权 | 无输入，输出 offset 物理地址与 length 字节数 |
| 15 | RETURN_EXTENT | 同上 | 无输入输出，释放栈顶一段 |
| 16 | PCI_BOOT_ENTRY | 初始 supervisor 映像 | 索引、object_token=0 → 本次 PC 引导的 PCI 身份，见 §12 |

### 2.4 权利位（冻结）

`QUERY = 1<<0`，`MMIO_MAP = 1<<1`，`DMA = 1<<2`，`IRQ = 1<<3`。互不隐含；每一处
操作与 DMA 方向均独立验证。`QUERY` 的资源索引仅在该 grant 的 generation 内有效。

### 2.5 错误值（冻结，负 i64，按本 ABI 命名空间）

`ok=0, invalid=-1, fault=-2, denied=-3, stale=-4, busy=-5, resources=-6,
no_device=-7, timeout=-8, closed=-9, io=-10, unknown=-11`。优先级：校验类
(invalid/fault) 先于授权类(denied/stale) 先于资源类(busy/resources) 先于设备类。
SDK 映射在实施 PR 的头文件中一一对应，不得新增未登记错误值。

### 2.6 输出字段（固定宽度 u64，未用字段必须 0）

`token, generation, rights, length, offset, attributes, address`；不输出内核指针或
任意物理地址（设备可见地址仅限 DMA_ALLOC 契约内）。

## 3. 对象模型

grant 绑定（设备实例、owner 进程生命周期身份、generation）；设备独占一个 owner，
竞争返回 BUSY；generation 耗尽拒绝新分配而非回绕。MAP/DMA/IRQ 对象均派生自 grant，
父 grant 关闭则级联终止。

## 4. IRQ 与时间

IRQ 到达：内核按路由屏蔽并记录待处理事件、唤醒 WAIT；ACK 后按平台路由语义恢复
递送，设备原因由用户驱动读取清除。事件积压有界计数、溢出状态与可恢复/失败规则，
不无限排队、不丢唤醒。EOI/屏蔽不执行设备队列逻辑、不隐式推进系统时间（C29）；
诊断有界且不改功能。WAIT 期限只接受系统单调绝对值（时间域契约），设备计数须显式转换。

## 5. 撤销与终止序（冻结）

REVOKE/CLOSE/exit/故障：① 标记 closing，阻止新提交；② 取消 WAIT，使全部
token 失效；③ 屏蔽并解绑 IRQ；④ 撤销 CPU 映射并同步 TLB；⑤ **撤销映射不等于 DMA
停止**——授权者/受控驱动须在相关权利撤去前完成设备协议停止，或经独立审查的总线
机制禁用 bus mastering 并确认终止；⑥ 仅在有可验证停止与事务排空证据时解除 pin、
归还页。设备无响应/超时/无法证实停机：设备标记不可用，DMA 页与必要对象
**quarantine**（禁止重分配与新 owner 复用），在途操作结果 UNKNOWN。

exec_prepare/exec_commit 在任何副作用之前检查设备所有权：仍持有或签发 grant 的
进程返回既有 `process_error_busy`，须先成功 CLOSE/REVOKE。这也包括 CPU 映射
已经消失但 DMA/IOTLB 尚未证明退休的 quarantine；不能把旧 root 移给 staging PID
后留下绑定原 PID 的对象。退出回收遇到保留对象时继续保留 owner/issuer 的进程记录、
CR3 和预算 domain mask，等待独立退休证明；没有证明时允许永久保留，不假报已回收。

## 6. ABI 登记

- 新设 reserved 段 **112–127「设备授权线」**（自原 112–65535 unallocated 中划出；
  扩大范围须再登记）。
- 认领：**112 `sys_device`**（设备授权/内核机制负责人；范围=本契约 v1；状态
  implemented_unverified；本轮已实现可调用后端，客体验收尚未运行）。
- 与 65/66 的关系：显示客户端 ABI 迁移期间保持不变；显示驱动迁出后 65/66 由
  用户态显示驱动服务承接，内核侧实现替换另行验收登记。

## 7. 迁移路线与客体验收

原路线的每步独立客体验收仍是资格记录要求；本轮用户授权实现与资格分开交付，
缺少客体环境不再阻止提交已完成的实现。当前已实现第 1 步后端和第 5 步网络纵切，
均为 implemented_unverified；第 2–4 步仍是后续迁移，不计为本轮完成。

1. 内核原语：授权表/代际、请求快照与校验框架、映射与 TLB、IRQ 路由与 WAIT/ACK、
   DMA 页池与 quarantine。验收：负向探针套件（越权、越界、代际、撤销竞态、
   DMA 终止证据缺失）+ 现有套件零回归。
2. 纵向切片一 = 显示迁移：virtio_gpu+display 迁为用户态显示驱动服务（0088 退出
   条件），显示定向回归验收；65/66 客户端零变更。
3. 输入：ps2 迁移（依赖 sys82 线的 PIO 泛化 + 本契约 IRQ；两线先对齐再动）。
4. 存储：ata 迁移（同上依赖），容量/写入/断电语义独立验收。
5. 网络：virtio-net 用户态驱动服务（webengine M3 的前置）。

## 8. 边界与非目标

- 本轮实现按用户授权推进；内核隔离默认不变，普通进程不能授予 MMIO/PCI IO/DMA。
- 未实现 IOMMU：获得 MMIO 的驱动属于受信驱动，能够填写设备 DMA 地址。
  handle/映射鉴权、pin、方向与配额不限制恶意驱动或设备发出的任意 DMA；v1 只授予
  受信驱动与设备组合。quarantine 仅处理无法确认停止时的内存回收，**不是硬件 DMA
  隔离**，不能把普通进程不能取得 grant 等同于已隔离受权驱动。
- pio_grant（sys82）线的资源模型、交接与隔离语义不在本契约内；两契约互不替代，
  IRQ 语义以本契约为通用出口。

## 9. 当前后端的精确 profile

接口和 SDK 分别为 `src/shared/include/xos/device_abi.hpp` 与
`src/user/include/xos/device.hpp`。请求头仍为 64 字节，输出精确 56 字节，均 8 字节对齐；
无输出的操作必须传 output_address/output_length=0，只有 IRQ_WAIT 可给 deadline。
所有输入先快照，输出在副作用前完整验证并 pin；无输出的撤销操作不回写请求结构。
DMA_ALLOC 失败引起自身 grant 终止且撤掉输出窗口时，清 pin、返回 FAULT，不再 copyout。

| 操作 | input_length / 子结构 | 输出解释（其余字段为 0） |
|---|---|---|
| GRANT | 32：process_object、device_instance、rights、reserved | token、generation、rights |
| QUERY | 16：index、reserved | token、generation、length、offset、rights、attributes；见下文 |
| MAP | 32：index、offset、length、permissions | token、generation、rights、length、attributes、address=用户 VA |
| UNMAP | 0 | 无；request.object_token 为映射 token |
| DMA_ALLOC | 32：length、alignment、direction、reserved | token、generation、length、address=用户 VA、offset=设备地址、attributes=direction、rights=CPU 权限 |
| DMA_RELEASE | 0 | 无；request.object_token 为 DMA token |
| IRQ_BIND | 16：index=6、reserved | token=事件、generation、offset=当前序号、attributes=IRQ |
| IRQ_WAIT / IRQ_ACK | 16：sequence、reserved | WAIT 同 IRQ_BIND；ACK 无输出 |
| REVOKE / CLOSE | 0 | 无；request.object_token 为 grant |
| BOOTSTRAP_CLAIM | 0；input_address/object_token 均为 0 | token、generation、rights；无调用者选择的设备、目标或权利 |

所有 reserved 必须为零。device_instance 编码为 `1 + (bus<<8 | slot<<3 | function)`，
范围 1..65536。GRANT 授权仅限真实 bootstrap supervisor 对其 owned building child；不支持
任意活进程转授，PID、名称、路径均不能替代主体认证。issuer/owner 任一退出或成功 exec
均触发统一撤销。另有 §10 的封存启动设备授权。当前接收未启用 bus mastering 的
network-class PCI type-0 function，以及 storage-class 的 `1af4:1042` / `1af4:1001`
现代 Virtio 块设备、class/subclass/prog-if 为 `01/08/02` 的 NVMe 控制器，
以及 class/subclass 精确为 `04/01`、vendor/product 精确为
`1af4:1059` 的 modern Virtio sound function。其他声卡、其他 multimedia subclass、
其他存储控制器与内核仍使用的显示、ATA 设备不在授予范围。
PIO、全局 PCI 扫描、任意 config 写接口均未开放。

QUERY 索引 0..5 是完整页隔离的 memory BAR，6 是独占 legacy IRQ；不存在的资源返回
NO_DEVICE。MAP permissions 仅 1（读）或 3（读写），user/NX/UC；BAR 边界、页对齐与
页粒度隔离在入口校验。平台 BAR 必须是非零、完整位于 4 GiB 以下的窗口；与规范化
固件 RAM 范围有任何重叠即拒绝。RAM 分配器的容量上限不再充当 MMIO 地址下界。
QUERY 的 0x100..0x13f 为**已授予设备的只读 256 字节配置快照**：length=4、offset 为
配置字节偏移、attributes 低 32 位为 8，高 32 位为配置 dword；物理 BAR base、ROM base
和 MSI message address 已清除。这个有限机制使用户驱动能发现 vendor capabilities，
不必授予 PCI I/O 端口；不解释 VirtIO 队列、不开放任意设备配置。

未授予 IRQ 的轮询设备在资源接纳时关闭 PCI INTx，MSI/MSI-X 必须原本已关闭。
队列的通知抑制不能替代这个机制；只有合法 IRQ_BIND/ACK 后端能重新启用对应中断。

系统最多 16 grants，派生映射总计 128；每进程 16 个 16 MiB slot，窗口
`0x210000000000..0x210010000000`。MMIO/DMA 映射同时受 process_max_pages 约束。
每个 grant 最多 1024 个 DMA 页、每 owner 最多 2048 页、全系统最多 4096 页，均含 quarantine 页；单 DMA 对象
最多 4 MiB、alignment 为 4096..16 MiB 的 2 次幂。真实连续物理分配、清零和 user-page
refcount 用同一 allocator，失败回滚，不把任意既存用户页“声明成 DMA”。方向为 1=to_device、
2=from_device、3=bidirectional；from_device 的 CPU 映射只读，其他两种读写。无 IOMMU
时方向和页配额不约束恶意设备的总线访问，仍要求受信设备与驱动组合。

当前可安全回收 DMA 的设备限于 VirtIO-net `1af4:1041` / `1af4:1000`，以及
Virtio block `1af4:1042` / `1af4:1001`、class/subclass `04/01` 的 Virtio sound
`1af4:1059`，均必须具有 modern common capability。
用户驱动写 reset 并等 device_status=0；内核仅以有界 UC
只读观察器核对该完成状态，同时禁用并读回 Bus Master Enable，然后才归还页。
依据 [VirtIO 1.2 §2.4.1 / §2.4.2](https://docs.oasis-open.org/virtio/virtio/v1.2/virtio-v1.2.html)：
设备报告 reset 完成后不得继续访问队列。该观察器服务回收证明和 §10 首次 DMA 门禁，不在内核驱动协议、
填写 ring、收发帧或执行 reset。PCIe Transactions Pending 清零本身**不是** posted-write
普适排空证明，当前没有采用该判据。其他设备请求 DMA 返回 NO_DEVICE。
每个受支持设备保留一个有界 observer 映射，最多 16 个，不计作用户 DMA 页泄漏。

NVMe profile 另以 BAR0 的 CC.EN 与 CSTS.RDY 为窄停止观察字段：两个位均为 0
且不是全 1 的不存在设备读值才接受 reset 完成。用户态驱动执行 controller
reset，内核不写 NVMe 配置、不识别命令或队列；首次 DMA 激活与关闭回收沿用
同一独立核对。仅清 CC.EN 而 RDY 仍为 1 不足以释放页。详细 profile 和规范来源
见 [NVMe 块后端](block_backend.md#f27-nvme-pcie-生产后端)。

DMA_RELEASE 先遮罩 IRQ、撤销该对象的 CPU 映射，再核对停止证据。成功时归还该对象页，
设备保持 bus mastering 暂停；以后 DMA_ALLOC 才重新启用。无法确认时级联终止 grant，
保留全部 DMA 页，返回 UNKNOWN。正常 CLOSE、issuer REVOKE、exit、fault 都遵守
相同页保留规则。未按设备协议 reset 的 kill/fault **可能 quarantine**，不承诺无条件回收。
撤销不会把仍能 DMA 的页归还给下一进程，quarantined instance 不允许新 owner 重用。

每个 DMA 对象记录仍存在的 CPU 页数。CPU 撤销成功移除的映射页不再计入
`user_pages`，但尚未释放的 DMA backing 继续计入同一进程树预算；部分撤销与
未发布分配回滚也保持这一转移。正常映射不重复收费，全部停止/失效证明成功后才
归还最后 charge。只检查 `mapped(pid)` 无法证明生命周期已经结束。

显式 `--dma-remapping-required` 构建另外在分配器启动前启用 Intel VT-d
default-deny，并把受支持根总线 NVMe 的 DMA 对象映射进独立 requester domain。
该 profile 的回收还必须确认 CPU/TLB 撤销、IOMMU context/IOTLB 失效和读写
drain；任一条件失败保留页与窗口。默认构建拒绝 DMA 和 PCI BME；原有未重映射
行为仅由 `--trusted-dma-without-remapping` 恢复，且不在恶意设备安全边界内。
受限硬件范围、Virtio 的明确拒绝及真实执行入口见 [DMA 隔离契约](dma_isolation.md)。

IRQ 只接受平台实际独占、未被其他 PCI function 使用的 3/5/7/9/10/11 路由；保留
timer、PS/2、COM1、RTC、ATA 路由。一次到达屏蔽路由并发布单调序号；屏蔽期间同一
未确认 level 合并，最多一个 pending event。序号耗尽停止发布并返回 IO，绝不回绕。
WAIT 仅接受上次已确认序号；0 deadline 或已过期且无 pending 返回 TIMEOUT；有 pending
先返回事件。ACK 精确匹配当前 pending 序号，重复或过期返回 STALE；清设备原因留给
用户驱动。ACK 成功才重新开启路由。WAIT 的检查、pin、阻塞登记与 IRQ 路由同一 CPU
中断 gate 串行化；退出/撤销唤醒为 CLOSED，输出窗口被其他 grant 撤掉时返回 FAULT。

宿主入口 `tests/ipc_device_host.py` 测真实 store/allocator；它替代硬件边界，不能证明
PCI、PIC、TLB 或 guest 调度正确。客体入口 `tests/device_abi_guest.py` 与
`tests/virtio_net_guest.py` 均未在本轮运行；完整负向权限、并发与同镜像回归仍待客体执行。

## 10. F09 初始 Files 的封存设备认领

operation 12 `BOOTSTRAP_CLAIM` 是 v1 的追加操作。`object_token/input_address/input_length`
必须为 0，output_length 必须为 56，其他请求约束与原 v1 相同。SDK 入口为
`xos::device::bootstrap_claim(device_output&)`。旧 operations 1–11 与结构尺寸不变，
旧内核拒绝未知 operation，调用方不得用旧 GRANT 伪造替代授权。

存储认领要求当前进程等于内核在启动时建立的初始 `files_pid`，同时具有 Files 角色标记、
非 supervisor、非 closing、无 pending replacement。调用者无法指定设备、PID、
权利或程序名。`XOS_BLOCK_VIRTIO_INSTANCE` 或互斥的 `XOS_BLOCK_NVME_INSTANCE`
由系统构建封存；两者均为 0 的默认 ATA 构建没有
可认领设备，非零构建固定授予 QUERY | MMIO | DMA。普通进程与 supervisor 返回
DENIED；无配置的真实 Files 返回 NO_DEVICE。单 owner、资源配额、代际、失败回滚、
退出撤销和 DMA quarantine 均复用原 store，不引入旁路。

该认领使用专用 bootstrap inspect；store 完成主体、现有 owner 和容量检查后才调用。
普通 GRANT 仍拒绝已有 BME/MSI/MSI-X 活动。bootstrap 仅对上述块设备 profile、固定权利
且 MSI/MSI-X 已关闭的设备先预留 pending observer，再屏蔽 INTx、清 BME 并读回。
grant 返回时 DMA 尚未激活；用户驱动 reset 并读回 status=0 后，在任何 feature/status
初始化之前申请新 DMA。内核第一次启用 DMA 时独立核对 status=0 和 BME/MEM 的成功
读回，之后才解除 pending。PCI 暂停不等同于 reset，不释放固件的 queue/buffer。

首次硬件写入后的检查/映射失败、未完成 reset 的 CLOSE，以及 disable 读回/unmap
失败都保留占用或隔离记录；后续任何权利组合的授予都不能覆盖该记录。重复 owner
在 inspect 前返回 BUSY，不触碰已有 grant 的 PCI command 或状态字。
该内部交接不增加 wire 字段、operation 或 syscall；固件早期 DMA 的适用边界与
本轮 QEMU/SeaBIOS 队列的 E820 保留证明见块后端契约及工作记录 `0dc058db`。

C20 必要性、现代 PCI profile、用户态队列及可执行验证见
[Files 块后端契约](block_backend.md)。新增代码不把 Virtio 初始化、队列或块请求放入
内核，Files 服务自身持有用户态驱动。原 ATA BIOS 路径继续作为明确的兼容 profile。

### Apple VZ 启动设备

Apple profile 的初始 console 与 Files 分别认领唯一 Virtio console 与唯一非 ESP
现代块设备。命令启动另有唯一的现代 Virtio socket，绑定初始 xew_agent 首代映像，
该身份与 console、Files 互斥。其直接子进程仅获普通程序能力，不能认领设备。
设备选择和权限由平台封存，op12 无参数，各自独占 QUERY | MMIO | DMA。
只交付 BAR0，不交付 MSI-X 表或 IRQ。首次 DMA 前必须在清除 BME 后观察 reset，
撤权走既有停止验证及隔离流程。实际边界见 [Apple 契约](apple_virtualization.md)。

### virt 串口服务

AArch64 virt 的启动控制台也使用 operation 12。内核按启动身份和映像代次选择
PL011，固定授予 QUERY | MMIO，窗口为一个 4 KiB 页。该非 PCI 资源的内部编号
为 65536。调用者不能选择地址、资源编号或权利。普通 GRANT 无法获得此资源。
串口服务负责轮询和字节传输，退出时关闭反向标准流并撤销映射。
此身份没有 DMA 权限。Files 的存储身份也不能认领串口。

virt 的 `--trusted-virtio` 配置只给初始 Files 封存 PCI 00:02.0 的现代块设备，
使用 QUERY | MMIO | DMA。默认配置拒绝工作盘 DMA。两种配置均不允许通过普通
GRANT 选择任意 PCI 功能。启动和撤销范围见[virt 契约](aarch64_virt.md)。

## 11. F29 modern Virtio sound 授予

F29 的受信用户态 PCM 驱动需要同一 QUERY/MMIO/DMA 生命周期，但此前平台只接纳
网络与块设备。现增加 `1af4:1059`、PCI class/subclass `04/01` 的精确组合，type-0
header、完整页 BAR、BME/MSI/MSI-X 未启用及 modern common capability 检查不变。
其他音频设备、PIO、任意 PCI config 写接口不因此开放。没有新增 syscall、操作、
权利位或结构；旧内核对这个音频 profile 返回 DENIED，调用者须如实报告不可用。

普通 GRANT 仍由真实 bootstrap supervisor 授予其 owned building child；音频服务
不能自行认领设备，§10 的 BOOTSTRAP_CLAIM 不支持音频设备。队列发现、
特性协商、PCM 控制/传输、欠载和停止策略在用户态。内核只复用现代 Virtio reset
观察器，设备 status=0 且 BME 清除读回成功才构成原有 DMA 回收条件；失败继续
quarantine，不把清 CPU 映射或停止客户端当作设备已经停止。

生产 PCI 后端的定向宿主回归、目标编译和 QEMU 设备身份观测见
[F29 sound grant](../work_log/3fd3f98d_f29_virtio_sound_device_grant_admission.md)。
这项平台准入不单独取得 PCM 播放或客体资源回收资格。

## Apple VZ 内存设备授权

仅初始 agent 的原始映像可领取。操作 14 选择空闲、1 MiB 对齐且完全位于同一可用
RAM 区的 256 页，保留至少 128 MiB 空闲页，最多持有 49152 段。没有合适的段时
返回 device_resources。内核记录段基址，用户态不能传入任意地址或映射这些页。
操作 15 要求同一存活授权，按后进先出释放，空栈拒绝。只有设备已确认的 deflate
才能由可信驱动发起释放。异常终止时未归还段继续隔离到 VM 销毁。普通分配路径
重新分配前清零。协议和使用边界见 [Apple VZ](apple_virtualization.md#18-virtio-balloon)。

## 12. PCI 启动清单

M2 已实现 sys112 v1 operation 16 `pci_boot_entry`，归属设备授权线。PC 引导时已冻结
PCI 资源。现有 QUERY 只能读取已授权实例，逐个试授会创建 owner 并影响设备状态。
依 C20/C22/C28，内核仅导出冻结清单的单条只读身份，供原始 bootstrap supervisor
选择用户态驱动。普通进程、Files 和驱动服务无此权利。枚举不探测端口、不读取实时配置、
不改变设备或授予资源。驱动匹配和启动策略留给用户态。

请求仍为 64 字节，token、deadline、flags、reserved 均为零。输入 16 字节
`device_resource_input{index, 0}`。输出为 8 字节对齐、32 字节小端
`device_pci_entry`，依序为 u32 version=1、size=32、index、count，u64 instance，
u16 vendor、device，u8 class_code、subclass、interface、revision。index 从 0 起，
count 最大 1024，按 BDF 递增，instance 为 1 + BDF。清单在一次启动内不可变，
重启后重新获取。无可用快照或平台未支持返回 device_io，越界或空表返回
device_no_device，身份不符返回 device_denied，结构与地址错误沿用 invalid/fault。
只在成功时写回。旧内核拒绝未知操作，管理器禁用依赖清单的启动，保留原有显式命令。
旧操作与布局保持原定义。任何实际授权仍由 GRANT 按当前平台状态独立复核。

SDK `device::pci_boot_entry` 校验响应的版本、大小、索引、总数、实例范围和厂商号。
管理器仅使用一次完整、严格递增且总数一致的枚举。若中途出错，已打印的行只供诊断。
旧用户程序继续使用 1–12。回退时可先在构建中关闭自动匹配，按显式实例管理，
再回退 supervisor、SDK 和内核。详见[实现与验证](../work_log/8b64dd81_driver_inventory_m2.md)。

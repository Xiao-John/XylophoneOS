# Files 块后端、现代 Virtio 与 NVMe

## AArch64 平台选择

AArch64 为 Files 显式选择用户态 Virtio 后端。内核依据平台和启动身份决定 op12
对应的工作盘。virt 的显式可信配置绑定 00:02.0。Apple VZ 按 EFI 设备路径排除
只读 ESP 后要求唯一 modern 块盘，拒绝歧义。单个工作盘使用 DMA32，64 位 MMIO
可位于 4 GiB 以上。命令与冷启动证据见 [XEW](../reports/xew_apple_vz/README.md)。

## 实现范围

F09 将 Files 的块访问统一到 `src/user/services/block_backend.hpp`：FatFs `diskio`、
私有持久槽、维护释放前的同步，以及 `block_bench` 都调用同一个扇区接口。
该接口的 `info/read/write/sync/read_only` 与文件协议分离，512 字节扇区、每次最多
8 扇区。FatFs 在适配层拆分更大的请求；范围检查采用减法，避免扇区加法回绕。

F27 增加内部 `query_geometry`，返回同一设备的 512 字节单位容量及
`logical_block_bytes`。Virtio 可接受 512 或 4096 字节逻辑块；ATA 保持 512。
`read/write` 的地址、计数与 Virtio 请求头始终使用 512 字节单位，不改已有
syscall、Files wire 或 SDK ABI。4096 profile 的起始扇区和计数必须为 8 的倍数，
每次仍最多传输 4096 字节；不对未对齐访问做读改写。容量须包含完整逻辑块。
未协商 BLK_SIZE 时按 512 处理，不读取该可选字段。

当前 FatFs 的 `FF_MIN_SS/FF_MAX_SS`、私有槽和卷布局仍固定 512。适配层在任何
卷或私有槽探测前明确拒绝 4096 profile，保留 `STA_NOINIT`，后续 I/O/同步为
`RES_NOTRDY`。支持 geometry 的用户态调用方可直接使用原始块后端。
本模块不宣称 4Kn FAT 挂载、4KiB 客体或 F27 整体完成；实现和实际宿主验证见
[F27 工作记录](../work_log/e37a0f27_virtio_4k_geometry.md)。

后端由系统构建封存，并写入 source digest 与 `manifest.json.storage_backend`。
PC Makefile 的普通构建、安装和运行目标以及 `build_candidate.py` 默认传入
`--qemu-work-disk virtio`，选择现代 PCI 00:06.0（实例 49）和受信虚拟机 DMA。
`WORK_DISK_BACKEND=ata` 对应 `--qemu-work-disk ata`，使用旧 ATA primary-master 并关闭 DMA。
该预设与显式 PCI 实例和 DMA 策略互斥。直接使用底层 `scripts/build.py` 且省略
QEMU 预设时，初始值仍为 `--virtio-block-instance 0`，使用 ATA。
非零值选择用户态现代 Virtio 驱动，设备实例编码为 `1 + PCI BDF`。
`--nvme-block-instance` 则选择同样编码的 NVMe 控制器 namespace 1；两种用户态
后端选项互斥。选择进入构建摘要、kernel bootstrap grant 和 manifest，初始化
失败不会转向其他控制器或命名空间。
初始化或 I/O 失败不会回退至另一块盘，也不会格式化介质。

Virtio 驱动代码位于 `src/user/drivers/virtio_block.*`，原生适配器为
`virtio_block_native.cpp`，由受信 Files 用户态服务持有。设备协议、协商、队列、
描述符、请求与 FLUSH 均在用户态执行；内核没有新增块设备业务驱动。
此实现不迁移现有 ATA PIO 内核代码。ATA 仍是 C26 登记的存量 C28 整改对象，
它的存在不构成新增内核驱动的依据。

## C20：初始 Files 如何取得设备权利

现有 sys112 GRANT 只能由真实 bootstrap supervisor 授予其 owned building child。
Files 由内核启动流程创建，既不是该 supervisor 的 building child，也没有设备权限。
用户态包装、程序路径或请求自报身份无法补足这一权限。因此在已有设备授权入口
登记 operation **12，BOOTSTRAP_CLAIM**，不增加新的块 I/O 系统调用。

存储认领只接受内核保存的初始 `files_pid` 对应的当前 Files 进程，且要求已有 Files 角色标记、
非 supervisor、非 closing、无 pending replacement。进程名、可执行文件路径与请求
均不参与认证。输入必须为空，object_token 必须为 0；调用者无法选择 BDF、目标 PID
或权利。设备实例来自系统构建，权利固定为 QUERY | MMIO | DMA。
普通进程和 supervisor 调用均返回 DENIED；ATA 构建中真实 Files 调用返回
NO_DEVICE。输出缓冲在任何副作用前验证与 pin，沿用 64 字节请求、56 字节输出和
现有错误数值。旧内核对 operation 12 返回 INVALID，operations 1–11 行为不变。

授权复用现有单 owner / generation / quota / revoke 表。重复占用返回 BUSY，
未能停止的旧生命周期保持 quarantine 并拒绝重新授予。exit、exec、故障和关闭
使用同一撤销路径。新增内核代码只负责主体认证、封存设备交接、只读资源描述、可撤销 MMIO、
固定 DMA 页及停止证据观察；不处理请求类型或 Virtio 队列。

### 固件状态的两阶段交接

普通 GRANT 继续拒绝已启用 BME 或 MSI/MSI-X 的设备。只有上述封存初始 Files 的
BOOTSTRAP_CLAIM 使用独立检查回调，并且 store 先核对主体、现有 owner 和 grant 容量，
随后才允许碰硬件。因此重复认领不会暂停、重置或改变已活跃的 grant。

该回调仅接收上述两个块设备 ID、固定 QUERY | MMIO | DMA 权利及原本关闭的
MSI/MSI-X。第一次 PCI command 写入前先预留 `bootstrap_pending` observer 记录；
再屏蔽 INTx、清 BME 并读回，随后检查 BAR 和安装只读 reset observer。暂停 BME
不是 reset 完成，也不释放或重用固件的 queue/buffer。任何后续检查、映射或读回失败
都保留占用记录，普通 QUERY/MMIO-only 授予也不能绕过该记录。

用户驱动通过 MMIO 写 status=0 并等待实际读回 0；紧接着在 ACKNOWLEDGE、DRIVER、
feature 或 queue 修改之前申请新 DMA 对象。第一次 DMA 启用必须由内核 observer
再次读到 status=0，并成功读回 PCI BME/MEM enable 才清除 pending。status=15/11
等非零值、缺少 observer、启用读回失败都拒绝启动。后续 DMA_ALLOC 沿用原生命周期。
尚未申请新 DMA 就关闭失败初始化，也不能删除未完成 reset 的 pending 记录。
disable 只有确认 BME/MEM 已关闭、INTx 已屏蔽且 observer 可安全释放时才移除记录；
失败读回或 unmap 失败均继续拒绝新 owner。此变化没有新 syscall、operation 或 wire 字段。

这不是任意固件 DMA 的早期退役方案：`memory_init` 早于 Files，且不会回收固件
保留 RAM。本轮 QEMU/SeaBIOS 实测旧 queue 位于 E820 type 2 的
`[0x1ffdd000, 0x20000000)`，恰在 type 1 RAM 上界之外；desc/avail/used 分别位于
`0x1ffdd000/0x1ffde000/0x1ffdf000`，索引均为 0，256 个 descriptor 的
address/length/flags 均为 0，没有活动 buffer。因此该 profile 的旧 queue 不会被
分配器提前重用。若其他固件把尚活跃 DMA 的队列或 buffer 留在可分配 RAM 中，
必须另有分配器启用前的隔离或可靠保留证明，不能用 Files 的晚期接管声称已支持。

## 支持的设备 profile

实现依据 [OASIS Virtio 1.2 CS01](https://docs.oasis-open.org/virtio/virtio/v1.2/cs01/virtio-v1.2-cs01.html)
§2.1/§2.4 设备状态与复位、§2.7 split virtqueue、§3.1 初始化、§4.1 PCI transport、
§5.2 block device。以下是本驱动的精确子集，不能据此宣称任意云服务器或 NVMe 支持。

| 项目 | 实现与限制 |
|---|---|
| 平台 | 单核 x86-64、小端、缓存一致的受信 DMA 设备；无热插拔 |
| PCI 身份 | `1af4:1042` 现代块设备；或 `1af4:1001` transitional 设备的现代 capability 接口 |
| 传输 | PCI type 0，4 GiB 以下且不与固件 RAM 重叠的完整页隔离 memory BAR；不用 legacy I/O port transport |
| capabilities | 各一个 common、notify、ISR、device configuration；检查链循环、对齐、长度与 BAR 范围 |
| 特性 | 必须协商 `VIRTIO_F_VERSION_1` 和 `VIRTIO_BLK_F_FLUSH`；接受 RO、BLK_SIZE；BLK_SIZE 若提供须为 512 或 4096 |
| 初始化 | reset 完成→首次 DMA 申请→ACKNOWLEDGE→DRIVER→特性→FEATURES_OK 回读→队列→DRIVER_OK 回读；失败撤销 |
| 容量 | 配置 generation 前后相同才接受容量；拒绝 0 容量；内部 LBA 为 u64，FatFs 当前 LBA_t 仍为 32 位 |
| 队列 | queue 0，8 个 split descriptors，一次仅一个请求；不协商 indirect、packed、event_idx、MQ |
| DMA | 一块连续、页对齐的 8 KiB 对象。用户 VA 用于 CPU 访问，offset 设备地址只写入描述符与队列寄存器 |
| 通知 | 轮询完成，单调绝对期限；关闭 PCI INTx，未启用 MSI/MSI-X，avail NO_INTERRUPT 仅作辅助抑制 |
| 请求 | IN、OUT、FLUSH；IN 的 data/status 可写，OUT 的 data 只读，FLUSH 没有 data descriptor |
| 非目标 | NVMe、AHCI、legacy virtio、4Kn FAT 挂载、共享中断、IOMMU、SMP、通用 ECS 资格 |

未协商 CONFIG_WCE。按规范，在协商 FLUSH 的此 profile 中按 writeback 缓存处理，
每个 `sync()` 都提交真实 FLUSH 并等待成功状态；没有“无 FLUSH 就返回成功”的路径。
RO 特性由驱动与 FatFs STA_PROTECT 同时反映；写入在发布描述符前拒绝。
RO 设备也必须提供 FLUSH，这是当前 profile 的明确限制。

## 队列与失败语义

第一个 4 KiB 页容纳描述符表、avail 和 used 环，以及唯一在途请求的 16 字节 header
（偏移 512）和 1 字节 status（偏移 576）。第二页完整留给最多 4096 字节的 data。
编译期检查各区间的对齐、边界与互不重叠。发布前填好描述符、ring entry 与 status
哨兵，再经屏障更新 avail index 并通知设备。完成后先读取 used index，
屏障后检查：只前进一项、head ID 精确为 0、used length 不越过可写总量、status
属于已定义值。成功读必须覆盖全部 data 加 status；成功写和 FLUSH 必须覆盖
status 的 1 字节。任何未验证的设备值都不能充当 CPU 数组索引或拷贝长度。
只有成功且完整的读才把 DMA 数据拷贝给调用者。u16 索引自然回绕，环位置独立取模。

描述符尚未发布时已过期，返回 TIMEOUT，未执行 I/O。已发布后超时、设备要求 reset
或完成记录损坏，返回 UNKNOWN，关闭并禁用此驱动实例，不自动重试，也不再次认领。
这类写请求可能已经改变介质，Files 适配层报告 I/O 错误，不能宣称未发生。
设备正常完成的 IOERR/UNSUPP 返回 I/O 错误，不拷贝读数据。

用户驱动先写 status=0 并有界等待，之后关闭 grant。内核独立关闭 BME 并读取
受支持设备的 reset status；只有 status=0 证明设备已停止队列访问才允许归还 DMA。
reset 超时仍调用 close，未证明停止的页进入 quarantine，绝不先 DMA_RELEASE。
原始 CPU 映射撤销不等于 DMA 停止。选择
`--trusted-dma-without-remapping` 时，受权驱动与设备仍属于信任边界，未实现 IOMMU。

底层隔离配置拒绝无重映射的 Virtio DMA。QEMU PC 预设显式选择上述兼容路径，
其信任范围包括模拟的 PCI 设备。NVMe 可另外选择构建封存的
`--dma-remapping-required`，通过[VT-d DMA 隔离](dma_isolation.md)在分配器
启动前启用默认拒绝，并把实际 DMA 对象绑定到独立 requester domain；无法
确认映射、撤销或 drain 时保持 quarantine。该选项不为未协商 ACCESS_PLATFORM
的 Virtio 宣称硬件隔离。

## F09 生命周期与容量变化

`disk_read`、`disk_write` 和全部有效 `disk_ioctl` 命令都要求已初始化的当前设备。
未初始化、失联或已失败状态返回 `RES_NOTRDY`，不提交请求、不填充容量输出，
也不把 `CTRL_SYNC` 当作成功。每次状态核对使用同一原始设备容量；容量改变
撤销旧状态，不能把旧文件系统直接解释为另一个容量。私有区仍独立记住原始
设备容量和公开区域容量，不产生双重分区偏移。

任一读写/flush错误使 FatFs 适配层清除该次初始化和容量。设备明确完成的 I/O
错误可由显式 `disk_initialize` 重新检查后恢复；未知完成、设备退出或几何变化
已关闭的 Virtio 实例不自动重新认领。失败的同步不能被下一次缓存命中改写为成功。

Virtio 的 `check()` 和每次提交、完成检查都在配置 generation 前后相等时读取
完整64位容量和逻辑扇区尺寸。容量缩小/增大/归零、逻辑尺寸相对初始化改变或持续变化的
配置均关闭旧队列。提交前发现变化不发布描述符；提交后发现变化返回 UNKNOWN，
不复制读取数据，仍沿原 reset/grant-close/DMA quarantine 流程清退。此行为是拒绝
在线更换几何，不是在线 resize 或热插拔支持。generation变化而几何相同可继续。

`virtio_block_guest.py --partitioned` 将已有 FatFs 工作卷放在首个MBR分区，后端
始终使用整盘LBA，分区位移由FatFs独占处理。现代及transitional客体增加一次全新
只读启动：真实Files写入返回read-only-volume，完整读取和真实FLUSH通过，退出后
全盘摘要不变。ATA只验证既有读写和冷启动，未借用Virtio的RO特性资格。

## F27 生产块设备观测

Files wire v2 operation **35 `storage_snapshot`** 为已分配的只读操作，复用现有
4096 字节 request/response 和 request ID，成功响应 `length=128`。仅允许启动时
内核建立的 bootstrap Files 请求/响应双端点；普通会话、自报 PID 或仅匹配一端
不授予权限。请求除 header/request ID 外必须清零。响应除 `data` 中的快照及
`length` 外保留既有零值；旧服务返回 `invalid`，SDK 保留原输出。
op33 的 80 字节布局、所有既有操作、syscall 与设备授权协议保持不变。

`file::storage_snapshot` v1 按自然 8 字节对齐排列，共 128 字节：

| 字段 | 类型与含义 |
|---|---|
| version, size, sampled_at_ns | u32、u32、u64；值为 1、128、应答时单调纳秒 |
| backend, flags | 两个 u32；backend 1=ATA、2=Virtio；flags 见下文 |
| sectors | u64；最后准入几何的容量，始终为 512 字节单位 |
| logical_block_bytes, queue_capacity, in_flight | 三个 u32；逻辑尺寸、描述符上限 8、当前已发布请求数 0/1 |
| available_index, used_index, reserved | 三个 u32；u16 环索引提升为 u32；reserved=0 |
| submitted, completed, failures | 三个 u64；已发布请求、已校验完成记录、已发布请求失败 |
| flush_submitted, flush_completed | 两个 u64；实际 FLUSH 发布、成功 FLUSH 完成 |
| reset_attempts, reset_completed | 两个 u64；实际 status=0 写入、随后读回 0 的次数 |
| last_result, last_close_result | 两个 i64；最后 read/write/flush 返回及最后 grant close 路径结果，使用 device v1 的 0..-11 错误域 |

flags bit0 为计数已观测，bit1 为已有准入几何，bit2 为驱动 ready，bit3 为驱动
失败闩锁，bit4 为只读，bit5 为计数饱和，bit6/7 分别说明两个结果字段有效，
bit8 为最后一次 reset 路径确认了 status=0。未设置结果有效位时对应字段为零，
含义是未观测而非成功。计数使用饱和加法，发生溢出尝试后 bit5 保持；计数作用域
为当前驱动对象/Files 生命周期，不持久化。`completed` 包括合法 IOERR/UNSUPP
完成，`failures` 包括这些错误与已发布后结果未知，不包括发布前参数或期限拒绝。

快照仅复制驱动本地状态，不触发设备初始化、配置读取、I/O、flush、reset 或重认领。
Files 未挂载或恢复失败仍可答复。驱动关闭后保留历史几何及计数，bit1 不表示设备
当前仍可用；本操作不作新鲜硬件探测。bit8 不证明内核 DMA 回收，也不证明设备之后
未再次启动。关闭结果未知仍沿既有隔离路径处理，诊断不清除失败闩锁。
ATA 尚无这些生产计数，backend=1，其余 provider 字段和 flags 全零，明确表示
未观测；查询不得通过隐式 ATA syscall 把未知改成成功。

`files-resources` 通过原生 `file::client::query_storage` 显示 geometry、queue、
flush 和 reset 记录，标记未知、饱和及 `kernel_dma_reclamation=unobserved`。
SDK 检查版本/长度、保留字段、计数关系、索引、几何和结果域；拒绝或畸形回复
保持调用方原快照。原生及 threading SDK manifest 登记 `file_storage_observation`，
完整 SDK/客体资格仍绑定各自构建和运行。

现有生产 `block_bench` 仅接纳同时匹配 bootstrap Files 双端点的管理会话；普通
会话在查询几何或读取介质前返回 `access_denied`。获准请求按实际逻辑块向上覆盖
末尾请求字节，4KiB profile 只发布完整 8 扇区读，先验证整个覆盖范围。成功仍
返回请求字节数，不返回磁盘内容、不写盘，也不添加隐式 flush。固定 512 与私有
槽公开区域边界保持。
定向验证见[工作记录](../work_log/b71d0f27_storage_observation.md)。

## F27 显式停止与重新认领

`block_backend::quiesce()` 关闭当前驱动队列并调用 grant close，同时封住普通
`query_geometry/read/write/sync` 的自动初始化路径。它不补发 flush、不重放请求，
不能把未知完成解释为未写盘。Files 必须先停止接收普通 I/O，退役打开的文件、
目录句柄、缓存与旧挂载，再明确调用 `reopen(geometry&)`；没有先 quiesce 的
reopen 返回 `block_error_denied`。失败时输出几何清零，后端继续关闭。

只有旧生命周期的 reset 读回与 grant close 均确认成功，Virtio 驱动才允许
明确的 reopen 重新 bootstrap_claim。停止证据失败是不可由该 API 清除的闩锁：
重复 close/reopen 继续失败，既不 MMIO 访问旧映射，也不分配新 DMA。内核仍独立
拒绝 quarantined owner；创建新驱动对象也不能绕过此检查。成功认领后重新协商
全部特性、几何与队列，旧请求与完成记录不复用。历史计数和最后 I/O 结果保留，
恢复调用不会将旧 `UNKNOWN` 改写为成功。Files 必须重新检查卷布局和持久状态，
不能把新几何直接用于旧文件系统缓存。

ATA 的现有系统调用没有 reset/reclaim 机制，quiesce 与 reopen 均明确返回
`block_error_denied`，不伪造恢复成功。定向驱动验证见
[显式恢复记录](../work_log/c62e0f27_explicit_storage_reopen.md)。

## F27 NVMe PCIe 生产后端

`src/user/drivers/nvme_block.*` 在受信 Files 用户态实现 NVM 命令集；原生
transport 沿用现有设备授权 syscall。内核只接受 class/subclass/prog-if
`01/08/02` 的 type-0 PCI function，映射资源并独立观察 `CC.EN=0` 与
`CSTS.RDY=0` 的停止证据。仅清 BME、仅清 EN 或读取不存在设备的全 1 值均不足
以重新启用/释放 DMA。内核没有 NVMe admin 命令、队列或块 I/O 实现。

此 profile 固定 namespace 1、4KiB memory page、各 8 项的 admin 和 I/O
SQ/CQ、一次一个请求。PCI BAR0 及门铃步长经过范围检查。24KiB 连续 DMA 对象
分别容纳四个队列页、Identify 页和数据页。驱动 reset 后申请 DMA，配置 admin
队列并 enable，执行 Identify Controller、Identify Namespace、Number of Queues、
Create I/O CQ/SQ。只接受无 metadata、无 protection information 的 512/4096
逻辑块；不启用 IRQ、SGL、PRP 链表、controller memory buffer 或多 namespace。

对外地址与计数仍为 512 字节扇区，只有生成 NVMe 命令时才换算为 namespace
逻辑 LBA 与零基 NLB。每次最多传输一页，使用一个页对齐 PRP；所有读写须覆盖
完整逻辑块。容量乘法和请求范围均检查溢出，64 位 LBA 不截断为 32 位。每次
I/O 前后实际 Identify namespace 并对比容量、逻辑尺寸和只读属性；变化关闭旧
生命周期，提交后的变化报告 UNKNOWN，读缓冲不复制。此简单轮询 profile 的
Identify 成本是有意保留的正确性边界，不宣称高吞吐或在线 resize。

完成项先检查 phase tag，再核对 CID、SQID 和唯一在途请求对应的 SQ head，
之后才推进 CQ doorbell。设备错误与未知完成分开；未知、超时、控制器故障或
畸形完成沿 reset/close/quarantine 路径退出。FLUSH opcode 0 真正提交至 I/O
queue 并等待成功 CQ，不以缓存存在标记代替持久化。显式 quiesce/reopen 与
Virtio 相同，不能清除未证明停止的闩锁。

观测 provider 为 `backend_nvme=3`。队列索引为 I/O SQ tail/CQ head（0..7），
计数只包括实际 I/O 命令；Identify 和队列管理不计入业务提交数。flush_completed
在成功 CQ 到达时增加，后续几何检查仍可能使调用返回 UNKNOWN。查询本身仅
复制本地状态，不发送 Identify。仍不以驱动快照宣称内核 DMA 已回收。

协议依据：[NVM Express Base 2.0e](https://nvmexpress.org/wp-content/uploads/NVM-Express-Base-Specification-2.0e-2024.07.29-Ratified.pdf)
的控制器属性、初始化、队列、Identify、Create Queue、Flush 与 reset；
[NVM Command Set 1.0d](https://nvmexpress.org/wp-content/uploads/NVM-Express-NVM-Command-Set-Specification-1.0d-2023.12.28-Ratified.pdf)
的 namespace 格式、Read/Write 与逻辑块定义。© 2008–2024 NVM Express, Inc.
当前实际验证见 [NVMe 工作记录](../work_log/d91a0f27_nvme_backend.md)。

## 可执行验证路径

宿主：

```sh
python3 tests/virtio_block_host.py --sanitize
python3 tests/fatfs_diskio_cases.py
python3 tests/pci_observer_host.py
python3 tests/ipc_device_host.py
```

驱动模型运行生产驱动代码，模拟设备侧 MMIO/DMA 完成；覆盖 feature 拒绝、RO、
范围、描述符方向、真实 FLUSH 结构、65536 次索引回绕、used id/length/index/status
错误、deadline 与 reset 拒绝。ASan/UBSan 检查与 guest 资格分别记录。
F27 同一 fixture 还覆盖 4KiB 读写、末块、对齐拒绝、真实 FLUSH、只读、未协商字段、
逻辑尺寸变化前后提交语义、reset 拒绝的 DMA 隔离及固定 512 FatFs 的显式拒绝。
PCI fixture 运行生产 PCI 后端，替代 PIO/页表硬件边界，检查现代块 ID、RAM 冲突、
未绑定 INTx 屏蔽、reset observer、两阶段接管、非零 status 拒绝首次 DMA、重复 owner
无副作用，以及暂停/启用/禁用读回失败和 observer 映射失败的隔离。它们不构成
真实硬件或云平台证明；实测固件队列边界见工作记录 `0dc058db`。

在具有仓库工具链的环境中：

```sh
python3 scripts/build.py --output-dir build/storage_virtio --virtio-block-instance 49 --trusted-dma-without-remapping
python3 tests/virtio_block_guest.py --system build/storage_virtio --backend virtio --output build/storage_guest_modern
python3 tests/virtio_block_guest.py --system build/storage_virtio --backend virtio-transitional --output build/storage_guest_transitional
python3 scripts/build.py --output-dir build/storage_ata
python3 tests/virtio_block_guest.py --system build/storage_ata --backend ata --output build/storage_guest_ata
```

QEMU 将 work disk 以 `if=none` 加 `virtio-blk-pci,addr=06.0` 连接；纯现代与
transitional-modern 分别设置 `disable-legacy=on/off`，均显式启用 modern。
Virtio case 不附加 ATA 工作盘。boot 介质采用构建产物 `xos-install.iso`。
fixture 通过 Files 写入、sync 并读回 8193 字节，关闭 QEMU 后用全新进程再次启动
并逐字节验证，最后离线 host export 再验证一遍；同时验证普通进程无法认领初始
Files 的设备。报告绑定 system source/artifact、fixture、镜像与 payload SHA-256。

该 runner 只操作新建的临时普通镜像。正常 sync 后冷启动持久性不等同于掉电原子性。
实际结果以对应运行报告与工作记录为准；本契约不把未执行的 guest 项写成通过。

### Files 管理恢复入口

Files op44 在认证 bootstrap 双端点和明确失效标志通过后，若驱动未失败且任一已配置
消费者健康则返回 busy。检查同时覆盖 FAT 和应用卷，应用卷整盘 profile 不会因为
FAT 未挂载而被强制丢弃。对故障卷先 suspend 应用卷，撤销其全部会话授权与打开描述，
再撤下 FAT 挂载，不调用旧 FIL 的 close/sync，撤销全会话句柄／cwd、对象、描述、
替换缓存和维护写入者，之后才 quiesce、fresh reopen。

重新认领后按封存布局恢复实际消费者：FAT 前缀仍要求 512 字节逻辑块，并执行真实
日志／孤儿恢复；start=0 的应用卷整盘 profile 跳过 FAT，可直接使用 4096 字节后端。
应用卷从持久根重新校验并恢复。全部已配置消费者恢复成功才返回 ok；任一恢复失败
均使两侧离线，并无 flush 地关闭新认领，不能留下可被普通请求重新使用的健康后端。
计数器高水位保持，旧句柄不能因复用而复活。失效后的失败保持离线，不能把旧写入
自动重放或宣告回滚。4Kn 不进入固定512 FatFs；ATA 和 private-slot 独立租约 profile
暂不支持该管理入口，副作用前拒绝。SDK 与监督 files-recover 调用同一生产入口。

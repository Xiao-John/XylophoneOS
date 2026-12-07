# F27：启动前启用与授权绑定的 Intel VT-d DMA 隔离

`--dma-remapping-required` 将 Intel VT-d 隔离要求封存进系统构建摘要和
`manifest.json.storage_backend.dma_remapping`。它要求同时选择根总线的
`--nvme-block-instance 1..256`；未提供受支持固件描述、寄存器能力不符或启用
确认失败均停止启动，不降级到未隔离 DMA。默认构建不授予 DMA，也不会开启
PCI Bus Master Enable。旧的未重映射设备路径只能通过显式
`--trusted-dma-without-remapping` profile 启用；该 profile 仅适用于受信设备，
明确位于恶意或已攻陷设备的安全边界之外。选择 PCI block storage 时必须同时
选择这两个 profile 之一；默认 ATA PIO 路径不需要 DMA。

## 固件、时序与支持边界

BIOS loader 校验 ACPI 后只向 boot_info v3 输出规范化的 remapping 描述，
不把 RSDP/DMAR 或固件指针交给内核。此版本接受一个 segment 0 DRHD：
INCLUDE_PCI_ALL，或单跳 endpoint scope 完整覆盖实际根总线 PCI function。
后者在 loader 中以只读 PCI 配置枚举逐项核对，遗漏、重复、bridge scope、
RMRR 或额外 unit 均拒绝。可有一个 IOAPIC scope，但此 profile 不启用 IRQ
重映射。内核还会在暂停 PCI 阶段拒绝桥和任何非根总线 function，才进入分配器。
不支持的或损坏的表显式拒绝。
MMIO 基址必须页对齐且在 4GiB 以下。内核只在 AP 准入和物理页分配器启用前
使用固定 supervisor-only UC 窗口 `0x31fff000`；页表页来自静态内核 BSS，
检查窗口未占用、寄存器不与规范化 RAM/ACPI 区域重叠，不做运行时重映射。

平台支持 legacy root/context 表、39-bit second-level 三级页表、DMA32 IOVA、
至少 64 个 domain ID，以及读写 draining。ECAP.C=1 时使用缓存一致的表遍历；
C=0 时先验证 CPUID 的 CLFLUSH 支持与 cache line 大小，对 root/context、
新建 walk table 以及每次修改的 parent/leaf 执行逐行 CLFLUSH 和 MFENCE，
再发布父指针或请求 invalidation；没有可靠 writeback 则拒绝启用。已有翻译、
advanced fault logging、queued invalidation、interrupt remapping 或 protected
memory 状态，以及需要显式 write-buffer flush 的能力组合均拒绝接管。
不启用 ATS、PASID、scalable mode、设备 IOTLB、fault IRQ 或中断重映射。

启用顺序是：暂停全部 PCI function 的 BME 并读回，安装全空 requester context
表，发布 root 地址，确认 SRTP，执行全局 context invalidation，再执行带读写
drain 的全局 IOTLB invalidation，最后启用 TE 并确认 GSTS。BME 暂停本身不被
称为排空证明。只有翻译启用确认成功后才进入 `memory_init`；此后所有未授权
requester 默认无映射。启动串口明确记录 `allocator_started=0`，不把稍后 Files
接管误称为启动前隔离。

当前启用 profile 只准入 bus 0 的 NVMe DMA grant。Virtio 尚未协商
ACCESS_PLATFORM，因此其 DMA grant 与内核 Virtio GPU 在此 profile 中明确
拒绝；显示沿用已有 VBE 路径。默认 profile 同样拒绝这些未隔离 DMA 路径；
显式 trusted compatibility profile 保留原有网络、声音、Virtio block 与 GPU
行为，但不声称抵抗恶意设备。这是一条实际可运行的受限 NVMe 隔离路径，不是
所有 PCI 拓扑或设备的 IOMMU 支持承诺。

## grant、映射与撤销

每个实际 requester 使用独立 domain；只有现有设备授权表批准的 DMA 对象
能够建立 leaf。IOVA 采用 DMA32 物理页的 identity 地址，现有设备对象 offset
语义与 wire ABI 不变。设备读、写、双向分别只授予页表 R、W、R|W；MMIO
用户映射不会变成 DMA 映射。walk table 由内核分配器取得，用户没有其 CPU 映射。
最多 16 个同时存在的 domain，每个有界 64 个 walk table；不够时显式拒绝。

DMA_ALLOC 首先要求完整的 allow/forbid/revoke provider；缺少任一 hook 时在分配
页或开启 BME 前拒绝。随后安装 CPU 映射，再准备完整 walk path 和 leaf，完成
context/IOTLB 失效确认后才允许启动设备 BME。发布前的确定性资源失败撤销 CPU 映射并退还页；
发布或硬件确认后的未知结果级联关闭 grant，保留 DMA 页与相关页表，拒绝新
owner。即使 allocation 返回失败，也不会把硬件可能缓存的页归还给其他进程。

DMA_RELEASE 和 CLOSE 仍要求设备协议的停止证明：NVMe 的 CC.EN 与 CSTS.RDY
均为零，以及 PCI BME 关闭读回。CPU 映射撤销成功后，清理 IOMMU leaf 或
requester context，完成 context/IOTLB 失效与读写 drain，才释放对应 backing
和 walk table。任何证明失败都保留资源并 quarantine；不尝试关闭 TE 来绕过
失败。协议 reset、CPU TLB 退休和 IOMMU 缓存退休是三个独立条件。

通用 device backend 的 CPU unmap 现在返回成功与否。CPU/TLB 撤销失败时保留
mapping、地址窗口、charge 与 backing；部分安装回滚失败也建立隔离记录。
已经撤销的前缀可幂等重试，失败页不会因为空表剪枝或 grant 关闭而提前释放。
该内部接口没有新增 syscall、设备 operation、Files operation 或 ABI 字段。

IOMMU 变更由内核内部互斥串行化；当前客体资格仍只覆盖一个 CPU。
Files `storage_snapshot` 的 `kernel_dma_reclamation=unobserved` 保持原义：
设备 reset 计数本身不证明此独立硬件隔离条件，查询不会触发任何 IOMMU 修改。

## 实现和验证入口

生产表构造、权限、失效顺序和保留规则位于 `platform/pc/vtd_remapping.hpp`；
`platform/pc/dma_isolation.cpp` 使用实际 PCI、MMIO 与物理页分配器，通用
`device_grants.hpp` 调用相同 allow/forbid/revoke hooks。块设备命令、NVMe
队列和持久化语义仍在 Files 用户态驱动中。

```sh
XOS_OUTPUT=build/f27_iommu
python3 tests/dma_isolation_host.py --sanitize --output "$XOS_OUTPUT/host"
python3 scripts/build.py --output-dir "$XOS_OUTPUT/system" --nvme-block-instance 49 --dma-remapping-required
python3 tests/nvme_block_guest.py --system "$XOS_OUTPUT/system" --output "$XOS_OUTPUT/guest"
```

host fixture 直接执行生产 remapper 与 grant store，模拟硬件缓存以及实际
三层表遍历，覆盖 requester/方向边界、负缓存、撤销 drain、未知结果保留和
CPU TLB 失败。非一致性模型只让硬件读取已经显式 writeback 的字节，涵盖发布
与撤销两方向。单一 guest 使用 Q35、一个 CPU、NVMe namespace 1 和 Intel
IOMMU，执行真实 Files 写入/sync/读回、健康挂载恢复拒绝与离线字节核对。
Q35 的光驱另接真实 PIIX IDE secondary-master，匹配现有 BIOS loader 的
ATAPI PIO 入口；NVMe 工作盘没有兼容 ATA 别名。
是否实际通过以[工作记录](../work_log/f0b10f27_vtd_dma_isolation.md)为准；此
runner 不注入 guest 故障，不宣称 4Kn FAT、断电、SMP 或物理设备资格。

实现参考 Intel 的 [VT-d architecture specification](https://cdrdv2-public.intel.com/831418/vt-directed-io-spec.pdf)，
[CCMD register](https://edc.intel.com/content/www/us/en/design/publications/12th-generation-core-processors-datasheet-volume-2-of-2/context-command-register-ccmd-reg-0-0-0-vtdbar-offset-28_1/)、
[IOTLB register](https://edc.intel.com/content/www/id/id/design/publications/13th-generation-core-processors-datasheet-volume-2-of-2/iotlb-invalidate-register-iotlb-reg-0-0-0-vtdbar-offset-508_1/)
[ECAP 表遍历 coherency](https://edc.intel.com/content/www/us/en/design/publications/14th-generation-core-processors-cfg-and-mem-registers/extended-capability-register-ecap-reg-0-0-0-vtdbar-offset-10/)、
[Intel instruction reference](https://www.intel.com/content/www/us/en/developer/articles/technical/intel-sdm.html)
与 [QEMU Intel IOMMU options](https://www.qemu.org/docs/master/system/qemu-manpage.html)。

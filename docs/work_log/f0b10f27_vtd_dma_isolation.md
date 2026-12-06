# F27：实际 VT-d DMA 域、启动门禁与失败隔离

日期：2026-12-06。依赖为 NVMe 后端与规范化 boot_info v3 的独立组合基线
`codex/f24-f27-boot-storage-base`；没有把 F26 应用卷改动带入此切片。

新增 `--dma-remapping-required`，在物理页分配器启用前安装 Intel VT-d
default-deny root/context 表并确认翻译开启。受支持根总线 NVMe 的 DMA grant
才得到独立 requester domain 和按方向授予的 leaf；实际申请、释放、关闭走
context/IOTLB invalidation 与 drain，不是单纯新增统计或硬件标签。
Virtio 未协商 ACCESS_PLATFORM，故本 profile 明确拒绝其 DMA/GPU，默认构建
行为保持。精确硬件边界和来源见[隔离契约](../contracts/dma_isolation.md)。

DMA 映射或撤销确认失败保留 backing 与 walk table。CPU unmap 改为可失败，
TLB 撤销不确定时同样保留地址窗口与 charge，包括部分安装的失败回滚。
失败 grant 不能通过重新申请或新 owner 绕过；没有清 TE 降级路径。

## 已运行

`tests/dma_isolation_host.py --sanitize` 直接编译生产 remapper 和 grant store，
ASan/UBSan 通过：

```
DMA_ISOLATION_PASS checks=2000598 default_deny requester_direction cached_revoke unknown_keeps_pages cpu_tlb_quarantine noncoherent_writeback
```

计数中的约两百万项来自两个有界 MMIO 失败等待循环，并非大规模 profile
矩阵。覆盖实际表遍历、缓存失效后的方向/请求者隔离、已映射与未映射缓存、
读写 drain、资源不足回滚、未知完成保留、CPU 撤销失败与映射中途回滚失败。
非一致性表模型只向硬件暴露已 writeback 的字节，发布与撤销均通过。
最终 host report SHA-256 为 `90ded00495cec895485875a7f34cb57a77d7fdab3207eb76333b585078b174c9`。

既有 PCI observer fixture 通过；既有真实 allocator/grant host 场景通过
`IPC_DEVICE_IMPLEMENTATION_SCENARIOS_PASSED=8`。该老 fixture 的 allocator
hooks 同步新增 physical pointer/limit，并把 RAM 判定收窄为真实测试区间，
避免把低于 64GiB 的 MMIO 误判为 RAM。原生 MMIO mapper、platform、PCI、GPU
和 kernel_main 的 freestanding C++ 语法编译通过。

## 客体验证

完整预发布 SDK 的 GCC 16.2 严格构建首先发现 NVMe submit 形参名遮蔽内部
queue 类型，改名后实际系统构建通过。真实 Q35 启动发现默认光驱接 AHCI，
与现有 BIOS loader 的 secondary-master ATAPI PIO 不符，因此 runner 显式
连接 PIIX IDE 光驱，NVMe 工作盘仍是唯一工作设备。

实际寄存器读取显示 ECAP=0xf42，即表遍历 C=0，原先 coherent-only
门禁不支持此设备。依据 Intel 规范补充 CPUID 认证的 CLFLUSH/MFENCE table
writeback，涵盖所有 parent/context/leaf 发布和撤销，并因此重跑上述同一
sanitizer。没有把 C=0 直接当作 coherent，也没有关闭 TE 或给所有 RAM
建立 passthrough 来绕过隔离。

继续定位 boot_info 看到 DMAR status2：实际表128字节、一个 DRHD flags0，
完整列出根总线 endpoint 和 IOAPIC scope。loader 原固定64字节 include-all
门禁先于内核 remapper 拒绝了该输入。补充有界 scope 校验及现存 root PCI
function 全覆盖核对；kernel 再拒绝桥和下级总线，未扩 ABI 或传入固件指针。
真实 loader parser 的既有9例及覆盖完整、缺失 endpoint、bridge scope、
include-all 非法混入 endpoint 四例通过
`bios_acpi_host PASS 13 production-parser cases`。

## 真实客体结果

完整预发布 SDK：GCC 16.2、NASM 3.02、QEMU 11.1.3。单 Q35/TCG CPU，NVMe
00:06.0 namespace 1、512字节 FAT 和真实 Intel IOMMU 设备。系统构建
`a91cc42e923dc40e` 的 source/artifact binding 在运行前后均通过：

- VT-d default-deny 在 `memory_init` 前实际启用；设备报告 C=0，实际走表
  CLFLUSH 写回。没有给所有 RAM 建立恒等透传域。
- 普通进程无法认领初始 Files 的 grant；实际 Files 写入8193字节并 sync，
  再次逐字节读取完全一致；退出 QEMU 后 host 导出同样完全一致。
- 健康挂载的 `files-recover` 返回 busy，不强制丢弃缓存。
- 生产观测为 backend=NVMe、ready，真实 flush 成功34次、初始化 reset 确认1次。

runner 输出 `NVME_VTD_GUEST_PASS`。guest report SHA-256 为
`a6cda9992ae74f11e50c1e6dd81a66e50321c3fe6246bed28fa53a4c8f753515`，证据
manifest SHA-256 为 `be56d0df68da03a4ba002ad63fd9b100ab8758e4a29d61723391673bceed7124`。
该运行使用共享工作树的完整源绑定，F26 application extent 明确为0；发布树
用独立 index 从声明的依赖基线选择 F27 路径，未加入 F26 文件或构建 hunk。

客体通过后的最终收尾仅将硬件表/寄存器头移到 `platform/pc`，并拒绝规范不
允许的 include-all/endpoint 混合输入。最终路径的同一 ASan/UBSan、13例
loader parser 和 GCC16 原生 DMA 对象严格编译均通过；这两处收尾后没有再次
运行客体。没有执行 guest 故障注入、故障重开、掉电、4Kn FAT、SMP、热插拔
或物理硬件矩阵；之前驱动/授权的定向 host 故障验证保持独立证据。

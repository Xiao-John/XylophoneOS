# F27：实际 NVMe 用户态块后端

日期：2026-12-06。父切片：`codex/f27-storage-recovery`。

新增用户态 PCIe NVMe NVM-command-set driver、原生设备授权适配和构建封存选项
`--nvme-block-instance`。固定 namespace 1；支持 512/4096 logical block、64 位
命令 LBA、真实 Read/Write/Flush、双队列 phase/CID/SQID/head 检查、前后 Identify
几何核对、明确 reset/close/reopen。内核新增的只是 PCI 准入和 CC.EN/CSTS.RDY
停止观察，没有块 I/O 或 NVMe 队列代码。默认 ATA 与已有 Virtio 选择保持；
两种用户态选项互斥，不发生失败后回退。

## 已运行

```
python3 tests/nvme_block_host.py --sanitize --output "$XOS_OUTPUT"/driver
python3 tests/pci_observer_host.py
```

host fixture 直接编译生产 driver、block_backend 和 FatFs adapter。ASan/UBSan
通过：`NVME_DRIVER_PASS checks=7265`、`NVME_BACKEND_PASS checks=530`。
覆盖 512/4096、真实 flush 的 volatile/durable 区分、队列 phase 回绕、完整 PRP
边界、64 位 LBA、只读、畸形 CQ、已完成错误、未知超时、reset 拒绝保留 quarantine、
明确重开不重放、几何变化及 metadata/page-size 拒绝。固定 512 FatFs 对 4Kn
明确拒绝。新增 `PCI_NVME_RESET_EVIDENCE_PASS` 与既有 PCI observer 路径全部通过。

原生 driver/native adapter/backend 的 freestanding C++ 语法编译通过；构建脚本
与 runner 的 Python AST 通过。发现 flush 成功计数应在实际成功 CQ 时更新，
而非后续 Identify 完成之后，修正后重跑同一 sanitizer runner。

未把宿主设备模型计为 QEMU、真实硬件、IOMMU 或通用云平台资格。此 profile
主动排除 metadata/PI、复杂 PRP/SGL、热插拔、多队列并发与 namespace 管理，
并将这些不支持的配置明确拒绝。

Files op35、SDK 和监督已识别 backend=3；op44 复用相同的队列停机、全句柄失效、
新grant及挂载恢复路径。生产Files/SDK定向fixture补NVMe kind回读，未改变wire大小。

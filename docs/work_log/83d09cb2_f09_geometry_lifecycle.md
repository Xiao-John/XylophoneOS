# F09 块几何、失败状态与持久性验收

## 实现

基线 main #476。FatFs diskio 在未初始化/失联/读写或flush失败后撤销当前容量，
禁止隐式重试、旧容量查询和虚假sync成功。Virtio在状态查询、提交和完成时重新
核对稳定的64位容量及512字节逻辑扇区；不支持的几何改变关闭旧队列，提交后的
变化明确是未知结果。使用已有用户态driver和grant/reset/DMA隔离路径，未增加
内核块业务、syscall或设备权利。默认ATA和现有镜像格式保持支持。

## 已运行宿主检查

- `tests/fatfs_diskio_cases.py`：29个生产适配层检查通过，含2^32跨界、容量截顶、
  初始化前拒绝、失联/flush错误后零提交、输出不变、显式恢复和几何更换拒绝。
- `tests/virtio_block_host.py --sanitize --output build/f09_virtio_host`：实际用户驱动
  MMIO/DMA模型通过ASan/UBSan；65536次队列索引回绕、14设备profile、9类完成
  故障、2种超时复位和8种几何生命周期检查通过。3,159,511个断言包含模型边界
  检查，不能当作同等数量独立用例。只读/缺设备FatFs模式另通过408/9个断言。

## 客体入口

`tests/virtio_block_guest.py --partitioned` 增加MBR工作盘以及modern/transitional
只读冷启动验证。新普通ATA build `827547fce0414c4f` 与Virtio build `9a7b604fc4f033f5`
已全部通过：ATA两次启动，modern/transitional各三次启动（含只读）。每个guest要求新镜像、完整源码/系统/SDK/fixture绑定、8193字节写同步、
全新QEMU冷读和离线比对；只读阶段额外验证错误码、同步和全盘摘要不变。

[独立公开证据](../reports/f09_block_lifecycle_20261129/README.md)保留原串口、
实际源/工具/镜像身份；源码生产提交为 `82af6844`，后续证据提交不改绑资格。

真实ECS、物理硬件、NVMe、IOMMU、掉电原子性、在线resize及SMP未运行。

# F27：Virtio 4KiB 逻辑块与块后端几何

基线：`main@762a21e`。本模块实现用户态 Virtio 原始块 I/O 的 4KiB profile，
不改变公共 ABI，不新增驱动、内核数据通路或依赖。

## 行为与边界

- `virtio_block` 在同一稳定配置快照中读取容量及逻辑块尺寸，接受 512/4096。
  容量与请求头 sector 继续采用 Virtio 1.2 §5.2.4/§5.2.5 的 512 字节单位；
  不将 4KiB 逻辑块编号直接写入请求头。未协商 BLK_SIZE 则使用 512。
- 4KiB 读写要求起始扇区与计数均对齐 8；现有 4KiB DMA 数据区容纳一个逻辑块。
  不支持的块尺寸、非整块容量、部分块、超范围和过大请求均拒绝，不发布描述符。
- 容量及逻辑尺寸都绑定当前设备生命周期。提交前变化关闭队列；提交后变化为
  `UNKNOWN`，不复制读数据。真实 FLUSH、只读和 reset/close/quarantine 语义保留。
- `block_backend::query_geometry` 使用户态调用方取得实际逻辑尺寸；既有
  `info/read/write` 的 512 字节单位保持。ATA 查询由原 sys26 返回容量及固定 512。
- FatFs 仍配置为固定 512，私有槽也依赖此布局。因此 `disk_initialize` 在
  卷/私有槽访问前拒绝 4KiB，`STA_NOINIT` 保留，I/O/同步返回 `RES_NOTRDY`。
  原始块后端的对齐读写和 flush 可正常使用，不隐式回退 ATA 或格式化设备。

修改文件：`src/user/drivers/virtio_block.{hpp,cpp}`、
`src/user/services/block_backend.{hpp,cpp}`、`src/user/services/fatfs_diskio.cpp`、
`tests/fixtures/ipc_device/virtio_block_host.cpp`、`tests/virtio_block_host.py`，
以及[块后端契约](../contracts/block_backend.md)。新贡献采用 Apache-2.0，未修改第三方文件。

## 实际验证

工具：Debian GCC/G++ 14.2.0。输出放在工作树外的本模块专用目录，未使用共享
`build/`。以下 `${F27_OUT}` 表示该输出目录，可选择任意可写位置复现。

```sh
python3 tests/virtio_block_host.py --sanitize --output "${F27_OUT}/virtio"
mkdir -p "${F27_OUT}/ata"
c++ -std=c++17 -O1 -w -I src/third_party/fatfs -I src/user/include \
  -I src/shared/include tests/fixtures/fatfs_diskio/diskio_cases.cpp \
  src/user/services/fatfs_diskio.cpp -o "${F27_OUT}/ata/diskio_cases"
"${F27_OUT}/ata/diskio_cases"
```

结果均通过：生产驱动、块后端和 FatFs 适配层共同编译运行，ASan/UBSan 无诊断。
沿用 runner 的 `detect_leaks=0`（该 fixture 不分配堆内存）。输出为：

```text
VIRTIO_BLOCK_HOST_PASSED assertions=3169248 logical_block_bytes=512,4096 queue_wrap=65536
VIRTIO_BLOCK_FATFS_PASS mode=readonly assertions=414
VIRTIO_BLOCK_FATFS_PASS mode=missing assertions=9
VIRTIO_BLOCK_4K_BACKEND_PASS assertions=335
FATFS_DISKIO_CASES_PASSED=29
```

`virtio/report.json` SHA-256：
`ea62e781a62144fa52a4e0af16b0331aff4e789af1f53b43507394d4f7d58c6a`。
该报告同时记录输入源码 SHA-256；真实设备 MMIO/DMA 由宿主 fixture 模拟。
ATA 适配检查使用 syscall stub，验证既有容量、读写、失败、恢复与 64 位算术，
不构成 ATA 实机验证。`git diff --cached --check` 通过。

## 未运行与下一模块

本次未运行完整目标构建、QEMU 或真实设备，旧 512 guest 资格保持原源码范围。
没有宣称 4Kn 文件系统挂载、在线 resize、NVMe、IOMMU、并发队列或 F27 整体完成。
后续可为独立应用卷接入 geometry-aware 原始块 I/O，并在实际 4KiB 虚拟盘上
验证读写、真实 FLUSH、reset 和冷启动；FatFs 4Kn 需单独完成卷布局/私有槽适配。

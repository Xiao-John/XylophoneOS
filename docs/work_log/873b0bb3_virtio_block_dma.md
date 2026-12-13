# 873b0bb3 · Virtio 块设备单请求 DMA 压缩

[块设备契约](../contracts/block_backend.md)规定深度 8 的 split 队列只有一个请求在途。
`src/user/drivers/virtio_block.hpp` 把队列、16 字节头和状态字节放在第一页面，
头和状态偏移分别为 512、576，第二页完整保留给最大 4096 字节传输。
编译期验证对齐、区间边界与互斥。驱动仍按同一双向 DMA 对象申请、复位和撤销。
每个实例的连续分配及初始化清零从 16,384 字节降至 8,192 字节。

## 验证

基线 `182b02be94f6a08e26ec3641226e3186a272ca33`，独立模块，无新 ABI 分配。
宿主 macOS arm64、Python 3.12.15、Apple Clang 21.0.0。
`python3 tests/virtio_block_host.py --sanitize` 使用生产驱动、块后端和 FatFs 适配器，
`tests/fixtures/ipc_device/virtio_block_host.cpp` 观测到一次实际申请 8192 字节，
检查整页读的三个描述符地址和长度。主组 3,169,636 次断言，覆盖 65,536 次
索引回绕及 FLUSH。只读、设备缺失、4K 和重新认领各组均通过 ASan/UBSan。

合并测试使用本轮五项优化的统一镜像，`python3 scripts/build.py --virtio-block-instance 49`，
x86_64-elf GCC 16.2.0、Binutils 2.47.20260726、NASM 3.02、QEMU 11.1.2 TCG 单 vCPU。
构建号 `b3b46716d234ae97`，ISO SHA-256 `04a8d275531d8de280422be2c45f5807ba0bf58dd6b785efc6b5f79f0f1cf0ad`。各分支单测与整合镜像分开记录。
未运行固定 QEMU 11.1.3、SMP 和物理硬件。

`python3 tests/virtio_block_guest.py --system build --output build/vblk --backend virtio`
通过 5 项，包含写入、冷启动回读、只读运行、只读盘摘要一致、离线比对 8193 字节。
工作盘使用 Virtio modern，客体回执为 `build/vblk/report.json`，宿主回执为
`build/virtio_block_host/report.json`。下一步可在相同系统上单独复验 transitional 设备。

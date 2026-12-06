# F27：生产块设备观测与 4KiB benchmark 消费者

本模块接续 PR #560 的 `b0b94fb`，通过独立 PR 交付。其基础为已实现的 512/4096
原始块后端，不要求将 4Kn FAT 当作可挂载卷。

## 已实现

- Virtio 在真实发布、已校验完成、失败、FLUSH 与 reset 点记录饱和计数。
  `observe()` 只复制当前驱动状态，查询不接触 MMIO 或设备授权，也不初始化设备。
  关闭后保留最后准入几何与计数；没有声称内核 DMA 已回收。
- block backend 提供相同只读观察，ATA 明示未观测。Files 新增 op35、v1/128-byte
  独立快照，核验 bootstrap 双端点及空请求，故障或未挂载时也可读取。
- 原生 SDK 检查完整响应形状、版本、flags、几何、索引、计数关系及错误域，失败
  保留调用者输出。`files-resources` 显示存储/队列/flush/reset；SDK 能力清单同步。
- 生产 `block_bench` 按 logical block 完整覆盖末尾请求字节，先检查整个范围，
  4KiB 设备不再因最后不足 4096 字节而失败。成功返回原请求 length，过程只读；
  512 行为、私有槽公开边界和现有设备失败闩锁保持。

公共分配仅为 Files op35，已登记 [ABI](../contracts/abi_registry.md) 与
[块后端契约](../contracts/block_backend.md#f27-生产块设备观测)。未新增 syscall、
驱动或第三方依赖；新代码 Apache-2.0，既有 MIT 声明保留。

## 必要验证

G++ 14.2.0；所有产物在本模块独立的工作树外目录 `${F27_OBSERVE_OUT}`。

```sh
python3 tests/virtio_block_host.py --sanitize --output "${F27_OBSERVE_OUT}/driver"
python3 tests/f27_storage_observation_host.py --sanitize --output "${F27_OBSERVE_OUT}/service"
c++ -std=c++20 -ffreestanding -fno-exceptions -fno-rtti \
  -I src/shared/include -I src/user/include -I src/third_party/fatfs \
  -fsyntax-only src/user/programs/supervisor.cpp
```

生产驱动 ASan/UBSan 通过，输出主组 3169634 assertions，4KiB backend 336；
覆盖发布瞬间 in-flight、合法错误完成、成功/失败 flush、未知写入与 reset 拒绝、
未打开和失败后纯查询，以及饱和计数。既有 readonly/missing 模式通过。
Files dispatcher 与真实 SDK 的 instrumented-backend 宿主组通过：

```text
F27_STORAGE_OBSERVATION_PASS authority wire_validation failed_backend no_io
F27_STORAGE_BENCH_PASS logical_4k rounded_tail bounds legacy_512
```

首轮新 Files fixture 因缺少 `device_abi.hpp` include 编译失败，补充后同一组通过。
两 runner 使用 ASan/UBSan，按既有环境约束禁用独立 LeakSanitizer；无 sanitizer 诊断。
supervisor 生产入口语法检查通过。报告各包含输入源码 SHA-256：

| 报告 | SHA-256 |
|---|---|
| driver/report.json | `c665cfe9363e6b35299343f2406013197a4f22a74d29eef5a85907c2c73cf7af` |
| service/report.json | `2e388823ee9fffeef5cc35d9c399996f63f2e8f3984592756c7f83e281cee636` |

未运行完整 SDK/镜像构建、QEMU 或真实设备。driver fixture 执行真实队列代码，
设备 MMIO/DMA 由模型提供；Files fixture 执行真实 handler/SDK，以受控后端验证
权限和调用边界。不能从这些宿主结果推断客体或硬件资格。

## 后续边界

此模块不实现自动 reopen、未知写重放、4Kn FAT、NVMe、IOMMU 或并发队列。
安全恢复应先建立消费者撤销和 remount/应用卷恢复事务，再由显式操作尝试新设备
生命周期；当前诊断不会清除 quarantined owner 或永久失败状态。

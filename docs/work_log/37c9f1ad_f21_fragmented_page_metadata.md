# 37c9f1ad · F21 碎片化物理内存元数据

基线 `3bc70106`，运行源码 `23f83163`。物理页分配器仍使用密集逻辑偏移，
启动可以将位图与引用计数放到多个不相邻的 RAM 区段。保留单区段优先，对
分段回退先选 4 GiB 以上的空隙，维护 DMA32 可用空间。全部布局规划成功后才
清零并保留，内核和引导载荷区始终排除。变更与边界见
[物理内存契约](../contracts/physical_memory.md)。

## 验证

```sh
python3 tests/foundation_memory_host.py --out build/f21_host
python3 tests/foundation_memory_host.py --sanitize --out build/f21_host_ubsan
python3 scripts/build.py --output-dir build/f21_metadata
XOS_QMP_TRANSPORT=pipe python3 tests/foundation_memory_guest.py \\
    --system build/f21_metadata --output build/f21_memory_guest
```

宿主普通和 UBSan 均通过生产物理页分配器及真实 x86 direct-map 夹具。
新碎片用例管理 1156 页，内核和载荷占掉大区段，四个孤立空闲页均只有
一页大小。两个高地址页承载本应需要连续两页的元数据，剩余一个低页可供
DMA32、一个高页可供普通用户分配。验证清零、引用及释放，页数全部恢复。
只剩一个空隙时不发布任何可分配页，低页、内核和载荷哨兵保持。用新夹具
链接原分配器时，在同一 1156 页准入断言失败。AArch64 freestanding 编译通过，
用于通用核心的编译检查。

本机 QEMU 11.1.2 使用同一绑定的 ISO 分别通过 1 GiB 和 5 GiB 启动、真实
高地址分配、每组 23 项显示与撤销检查。5 GiB 组分配实际达到 4 GiB 物理地址，
两组最终空闲页／任务／完成记录分别恢复到 `260410/3/1` 和 `1307898/3/1`。
客体前后核对 2539 项源码和 329 项产物。碎片回退的正反对照来自宿主生产分配器；
普通物理布局客体覆盖真实引导与显示生命周期。

| 绑定项 | 值 |
|---|---|
| 构建 ID | `774c47d214c0f988` |
| 系统清单 SHA-256 | `3bf120244c0bd388a4deececa9e96db0cb186a65cb49a3cc23dcd07ced7a19b8` |
| ISO SHA-256 | `a7d4d8bb0787743fbc5de69888d1a1f6941e89806b1e387b9c691a6e0e3d7954` |
| 最大外置占用 | `109360 KiB`；一套构建与串行 QEMU，容器 0 |

F21 后续仍需要定义压力阈值、回收及应急保留，并在 4 vCPU、8 GiB、40 GiB
的 ECS 参考预算中验证进程树压力归因、恢复及其他负载的前进。

# F27：显式停止与新生命周期认领

日期：2026-12-06。父分支：`codex/f27-storage-observation`。

## 生产行为

增加 block backend 的 `quiesce()` 与 `reopen(geometry&)`。正常查询不再能
越过显式停止状态；新入口只在服务先停止当前生命周期后才认领设备。驱动保留
reset/grant close 失败闩锁，内核 owner/quarantine gate 仍是最终授权边界。
成功 reopen 重建完整队列并重新读取几何，不重放任何旧写入或 flush；UNKNOWN
历史与真实计数保留。ATA 因缺少重置 ABI 明确拒绝。Files 端负责关闭句柄、
失效缓存及重新验证卷，本驱动入口不替代这些服务责任。

## 定向验证

运行：

```
python3 tests/virtio_block_host.py --sanitize --output "$XOS_OUTPUT/driver"
```

生产 driver、block backend、FatFs adapter 由同一宿主模型编译运行，ASan/UBSan
通过。新增 recovery 模式 923 个断言（包括边界模型检查），覆盖：活跃 owner
不能被 reopen 替换；未知写入确认停止后明确新认领；旧写入不重放；新几何与真实
I/O；停止失败后重复 close/reopen 继续拒绝；替换 driver 仍受 quarantine 准入；
backend 缺少 quiesce 拒绝；关闭期间普通 I/O 与 query 不重开；新 claim 失败保持
关闭且清输出；再次明确恢复可获得新逻辑几何。原 512/4096、只读、缺设备及队列
回绕模式同时通过，无 sanitizer 输出。

未运行完整镜像、QEMU 客体或真实硬件。本条记录的宿主设备模型不构成内核
PCI/IOMMU 或 Files 挂载恢复资格。

## Files/SDK 闭环

新增经 ABI 登记的 op44 storage_recover、原生 SDK 和监督 files-recover 消费者。
生产 Files 在失效标志和 bootstrap 双端点校验后撤销全部句柄、缓存、挂载，保留
句柄/inode 高水位，随后停止队列、重新申请设备、挂载并执行日志与孤儿恢复。
旧不确定写入不 flush、不重放；任何阶段失败继续离线。健康卷返回 busy，ATA 与
持有独立 private-slot 租约的构建在副作用前返回 not_supported。

`python3 tests/f27_storage_observation_host.py --sanitize --output "$XOS_OUTPUT/service"`
同时覆盖生产 Files dispatcher、SDK 和真实 FatFs 私有内存盘：双端点授权、明确失效
标记、健康卷拒绝、旧句柄失效、ID 不倒退、成功重挂载、reset失败不认领、新grant
拒绝和4Kn不误挂载。与驱动故障 fixture 共同构成 API/介质边界验证；客体未运行。

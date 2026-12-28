<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XEW Virtio balloon 实测

2026-12-28，Apple Silicon，macOS 27.3 (26C62)，客体 `07e5da6b332cb38a`。
[工作记录](../../work_log/8b40de17_xew_virtio_balloon.md) · [接口](../../contracts/apple_virtualization.md#18-virtio-balloon)

## 客体页与队列

[独立包](report.json) 在同一代次将工作容量从 6144 MiB 依次调至
6143、6144、512、6144、512、1025、6144 MiB。第一次完整缩容耗时
316.5 ms，空闲页从 1,561,240 降至 119,448，借出 1,441,792 个 4 KiB 页。
恢复耗时 361.9 ms，空闲页数回到初值。时间包含宿主命令往返。
每次调整后运行普通进程核验授权拒绝和 2 MiB 内存的清零、写入及读回。
自动休眠将 2048 MiB 工作目标调至 640 MiB，唤醒后恢复至 2048 MiB。

[回绕复测](wrap.json) 使用同一构建，设置 XEW_IDLE_SECONDS=0，
在同一常驻实例交替执行 `memory 512` 与 `memory 6144` 共 12 轮。
每条队列完成 67,584 次，每次 1 MiB，跨过 16 位索引回绕。
逐次核对借出页数和空闲差值，最终核对实例标识、hello 输出和同步停机。

## 宿主物理占用

[独立测量](footprint.json) 在 1024 MiB 客体中以四个进程各写入 160 MiB，
[终端原始记录](touch_serial.log) 保留进入用户态的串口消息。
进程退出后调至 512 MiB，设备确认 131,072 页。约 11.2 秒后，
同一宿主进程的 ri_phys_footprint 从 770,557,440 降至 770,541,056 字节，
RSS 从 775,716,864 增至 775,733,248 字节。恢复时空闲页数从 120,808 回到
251,880。此次只观察到 16 KiB 的物理记账下降，无法据此确认 macOS 已回收
512 MiB 物理内存。需要空闲时释放整个实例可选择 XEW_IDLE_ACTION=stop。

## 复测

```sh
make smoke_xew
mkdir -p build/xew_balloon
python3 tests/xew_balloon.py --output build/xew_balloon/result.json
python3 tests/xew_balloon_footprint.py --output build/xew_balloon/final
```

[回归摘要](regression.json) 包含 Apple、独立包与 QEMU virt 的原始回执摘要及哈希。
[分配器夹具](tlb.log) 在 ASan 与 UBSan 下运行。

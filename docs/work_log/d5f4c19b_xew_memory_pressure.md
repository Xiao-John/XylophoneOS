<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XEW 物理页回收与 macOS 内存压力

2026-12-28，`codex/xew_adaptive_threads`，起点 `7f5a9149`。
[平台契约](../contracts/apple_virtualization.md#19-macos-内存压力) · [实测](../reports/xew_pressure/README.md)

## 诊断与选择

上轮只观察借出页数和进程账本。本轮用 vmmap -resident 追踪同一个 VZ 进程的
1 GiB 客体映射。旧版从高地址向下挑选空闲段，包含从未实际写入的区域。
借出 512 MiB 后，脏页从 764 降至 480 MiB，驻留量保持 764 MiB。
用户进程释放的空闲页更可能已有宿主物理页。单改分配策略后复测，
脏页从 689.8 降至 178.0 MiB，驻留量保持 689.8 MiB。两次写入程序相同，
并发调度和释放顺序影响实际触碰到的独立物理页数。

`memory.cpp` 增加 8 KiB 提示位图，在用户页最后一次释放时记录其所在的
1 MiB 区域。借出前检查完整物理范围、分配位和保留预算，随后从高地址补足。
`device_tasks.inc` 保留按借出顺序逆序归还的所有权记录，扫描上界交由分配器
维护，归还后可重新选中。sys112 和 XEW1 格式沿用上轮分配。
宿主夹具初次用错旋转分配提示的位置，释放会把提示移回该页。修正后验证了
低地址已用段优先、候选重新占用、整段隔离和再次分配清零。

`resident_session.swift` 在主队列接收内存压力，串行处理空闲计时、借还、
手动暂停和唤醒。普通压力优先在线缩容。严重压力默认同步停机，确保释放
空闲实例的宿主进程，代价是下一次冷启动。可设置 balloon 模式保留代次。
活动命令、终端、待交付输入及手动暂停均推迟自动处理。

## 实测命令

macOS 27.3 (26C62)，Apple Silicon，Swift 6.4.4，macOS SDK 27.3，Python 3.12.15。

```sh
d=build/xew_pressure
mkdir -p "$d"
make xew
make smoke_xew
python3 tests/xew_pressure.py --output "$d/pressure"
python3 tests/xew_balloon_footprint.py --output "$d/balloon_footprint"
python3 tests/xew_balloon.py --output "$d/balloon.json"
python3 tests/tlb_rendezvous_host.py --output "$d/tlb" --sanitize
python3 scripts/build_aarch64.py --build-dir "$d/virt"
python3 tests/aarch64_boot_smoke.py --build-dir "$d/virt"
python3 scripts/build_aarch64.py --trusted-virtio --build-dir "$d/work"
python3 tests/aarch64_sdk_host.py --system "$d/work"
python3 tests/aarch64_native_smoke.py --system "$d/work" --denied "$d/virt"
```

## 结果

客体 `70aaeadd26421c5e`，独立 ZIP 105 个文件、1,072,731 字节，
SHA-256 `a714802551bed9cb2224007a0afd455f8b388ecbd965abc98edf0f42208fe233`。
最后一次压力测试输出目录为 `$d/pressure2`，包含命令执行中收到严重压力的用例。
最终宿主测量中，借出 512 MiB 后脏页下降 511.7 MiB，驻留量保持 684.7 MiB。
严重压力下独立验证了空闲实例同步退出、VZ 进程消失及工作盘内容恢复。
事件由测试版宿主在进程内注入，未制造全系统压力，尚未观测自然压力下
macOS 自行丢弃干净驻留页的时序。下一步在自然压力出现时对照同一进程
的压力级别、vmmap 映射、物理记账和压缩量。

宿主四组、Apple 实机 36 组、独立包八组、两个 SDK 各六项、QEMU virt
三项固件和五次启动的 14 项原生回归通过。ASan 与 UBSan 夹具通过。
Swift 链接仍报告本机 CommandLineTools 两个搜索目录警告。独立包本地签名
与压缩完整性检查通过。未运行 PC 客体。

许可检查通过 2694 项，公开增量 PUBLIC_READY，新增报告清单和暂存字节校验通过。
全仓清单检查仍有与基线完全一致的 19 项历史失败。

<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XEW Virtio balloon 与在线内存调节

2026-12-28，`codex/xew_adaptive_threads`，起点 `40ba1d2c`。
[平台协议](../contracts/apple_virtualization.md#18-virtio-balloon) ·
[设备授权](../contracts/device_authorization_v1.md) · [实测](../reports/xew_balloon/README.md)

## 实现

常驻 VZ 配置按 ESP 摘要启用内存设备。初始 XEW agent 运行 EL0 驱动，
复用现代 PCI 能力发现、BAR0 映射、两条独立的 split queue 和 DMA 页。
第一次初始化时未协商 MUST_TELL_HOST，VZ 拒绝 FEATURES_OK。
补上该位后，首次调节仍超时，原因是按需初始化执行的 reset 清掉了目标。
现在先初始化设备再建立 agent 通道。宿主下发目标后，驱动要等 num_pages
匹配才提交 PFN，按 used 回执更新 actual，宿主再发布确认值。

内核只接受经身份、代次和授权校验的空闲段请求。高地址优先，避免优先消耗
DMA32 低端页。以 1 MiB 为单位逐段借出，仅占用分配位和所有权记录，避免为了
借出而写满本来尚未触碰的 RAM。归还地址由内核栈顶决定。设备完成回执到达
之前保持隔离，正常分配路径再次清零。缺少连续段时报告实际完成量。

常驻控制器将内存调节、暂停和唤醒串行处理。查询不唤醒，显式工作容量在唤醒后
恢复，Xsh 保留的交互及后台作业不受自动调节。旧镜像走无气球兼容路径。
设备借出回执和 Darwin 物理记账分别验收，后者尚未观察到对应降幅。

## 复测

```sh
d=build/xew_balloon
make smoke_xew
mkdir -p build/xew_balloon
python3 tests/xew_balloon.py --output "$d/result.json"
python3 tests/xew_balloon_footprint.py --output "$d/final"
python3 tests/tlb_rendezvous_host.py --output "$d/tlb" --sanitize
python3 scripts/build_aarch64.py --build-dir "$d/virt"
python3 tests/aarch64_boot_smoke.py --build-dir "$d/virt"
python3 scripts/build_aarch64.py --trusted-virtio --build-dir "$d/work"
python3 tests/aarch64_sdk_host.py --system "$d/work"
python3 tests/aarch64_native_smoke.py --system "$d/work" --denied "$d/virt"
```

Apple VZ 和 QEMU virt 使用独立构建目录。宿主四组、Apple 实机 36 组、独立包
八组、两个 SDK 各六项、QEMU 固件三项与五次启动的 14 项原生回归均通过。
物理分配器夹具直接检查已占用页、隔离、归还和再次分配清零。未运行 PC 客体。
Swift 链接器报告本机 CommandLineTools 搜索目录警告，独立包本地签名验证通过。

同代次 12 轮 6144 → 512 → 6144 MiB 后，两条队列各完成 67,584 次，
越过 16 位回绕后空闲页恢复，hello 和同步停机通过。独立物理记账测试的
512 MiB 借出对应约 11.2 秒后下降 16 KiB，详见实测报告。

许可检查通过 2693 项，公开增量 PUBLIC_READY。人工复核的临时目录为按
有效 UID 生成的控制端点。新增报告清单通过，历史 19 项失败与基线一致。

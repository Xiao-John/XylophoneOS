# F29 Virtio sound device grant admission

2026-12-06，基线 `8c07369db76945044f73e6beaabdc70ea432f40b`。
本模块为 F29 用户态 PCM 驱动补齐设备授予前置；不包含 PCM 协议、服务或播放实现。

## 改动与权限边界

- `src/kernel/platform/pc/pci.cpp` 只新增 vendor/product `1af4:1059` 且
  class/subclass `04/01` 的 type-0 音频 function。它复用现有 BAR 校验、MMIO、
  DMA 和 modern Virtio reset 观察器，不把 PCM 队列/传输放入内核。
- 普通 GRANT 的 supervisor、owned building child、独占/代际/配额边界保持。
  BME、MSI/MSI-X 活动设备拒绝；轮询设备继续屏蔽 INTx。
- 音频不进入初始 Files 的 BOOTSTRAP_CLAIM。AC97、其他声卡、其他 multimedia
  subclass 或缺 modern common capability 的 DMA 申请仍拒绝。
- 设备完成 reset、BME 清除及 readback、observer 关闭/失败隔离均沿用现有机制。
  无 IOMMU，不承诺恶意受权驱动或设备的 DMA 硬件隔离。
- `scripts/device_manifest.py` 同步精确 profile；公共 syscall、wire、SDK 布局
  和冻结编号均不变。旧内核对音频 profile 返回 DENIED。

## 实际验证

`python3 tests/pci_observer_host.py` **PASS**。runner 编译未提取/替换的生产 PCI
实现；夹具仅替代 PIO 与页表边界，加入三个 sound 场景：

1. 授权前拒绝错误主体、只读配置查询、旧 owner 拒绝关闭、非零 reset 状态拒绝
   回收、reset=0 后关闭、旧 token 失效、新代际重新接纳。
2. 错 vendor/product/subclass/header、缺现代能力与 Files bootstrap 拒绝。
3. BME/MSI 活动设备不写硬件而拒绝；BME 拒绝清除时保留 observer、不准新授予，
   随后真实清除读回才关闭。原网络/块 observer 与 Files bootstrap 场景仍通过。

宿主 `c++ (Debian 14.2.0-19) 14.2.0`，`-std=c++20 -O2 -g -Wall -Wextra -Werror`。
固定 SDK 的 `x86_64-elf-g++ 16.2.0` 另对生产 `pci.cpp` 做对象编译：

```sh
x86_64-elf-g++ -std=c++20 -O2 -Wall -Wextra -Werror -Wconversion -Wshadow \
  -ffreestanding -fno-exceptions -fno-rtti -nostdinc++ -fno-pie -fno-pic \
  -mno-red-zone -mgeneral-regs-only -I src/kernel -I src/kernel/include \
  -I src/shared/include -c src/kernel/platform/pc/pci.cpp -o "$XOS_PCI_OBJECT"
```

QEMU 11.1.3（Debian `1:11.1.3+ds-2`）实际启动 `-machine pc,accel=tcg -nodefaults
-display none -S -qmp stdio -audiodev none,id=f29 -device virtio-sound-pci,audiodev=f29`，
`query-pci` 返回 vendor=6900 (`1af4`)、device=4185 (`1059`)、class=1025 (`0401`)，
随后 QMP quit，退出 0。这只确认设备身份，未执行 XOS 客体或播放声音。

工具取自仓库锁定的 `xos-sdk-preview-2-linux-x86_64.tar.zst`，SHA-256
`60df6913fe2a56517e645c93673ebd9590ba3dd90acc56030c80c3738955cac9`。
源码树与构建输出隔离；定向测试自动清理临时产物，无新报告目录或旧资格改绑。
`git diff --check` 通过。

## 下一步

用户态 Virtio sound 驱动与 PCM 服务使用上述精确 profile 接入真实控制/播放队列，
再在同一源码/镜像验证短 PCM 输出、停止、错误与资源生命周期。当前模块的
`guest_qualification=not_run`，不代表 F29 或 PCM 阶段已完成。

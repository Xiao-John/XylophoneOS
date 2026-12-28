# 11d48d40 双目标引导管理与 GRUB EFI

2026-12-25，基线 84a194e1。B1、B2 的宿主入口、ESP 布局、维护和使用步骤见
[引导管理](../boot_manager.md)。`scripts/boot_manager.py` 复用 FAT32 生成器，
`src/boot/uefi/` 负责槽选择、候选校验、加载与交接。选择独立 EFI 链式启动以复用
同一交接契约。GRUB 2.12-9+deb13u4 取自锁定的 Debian 包，版本、二进制、来源及
源码哈希见 `config/grub_efi.json`。许可证登记位于 `licenses/components.json`。

```sh
python3 tests/uefi_host.py
python3 tests/boot_manager_host.py
python3 tests/boot_manager_smoke.py --inputs build/arm_port --output build/arm_port/matrix_a1
```

QEMU 11.1.2 TCG。输入为 PC 78509c84c46031de 和 ARM c8cbc664aceb3647。
宿主管理 4 组、双目标 ELF 各 21 项及内存图通过。16 次固件启动分别检查直接 EFI 的
默认、键入 B、首槽损坏回退、全坏、策略损坏和两种 GRUB 的默认、键入 B、回退。
负例检查内核未获控制。详见[镜像与原始串口摘要](../reports/aarch64_a1_boot/boot_matrix.json)
和[串口文本](../reports/aarch64_a1_boot/boot_matrix_serial.json)。本组未测试物理机、
Secure Boot、交接后的自动回退。下组随 ARM 用户态重跑同盘矩阵和 PC BIOS。

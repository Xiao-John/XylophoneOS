# XOS 引导管理

## ESP 与固件契约

每份受管 ESP 含一套或两套独立目标。使用 MBR 类型 0xEF、FAT32 和大写 8.3 名。
固件通过 `EFI/BOOT/BOOTAA64.EFI` 或 `EFI/BOOT/BOOTX64.EFI` 进入相应目标。
直接模式由 XOS 读取策略，GRUB 模式由独立 GRUB EFI 菜单选择并 chainload
同分区 `EFI/BOOT/XOSAA64.EFI` 或 `EFI/BOOT/XOSX64.EFI`，传入 `xos-slot=A` 或
`xos-slot=B`。两条路径复用 XOS 的内核检查、内存图和固件退出流程。

根目录 `AA64.CFG` 和 `X64.CFG` 分别是 20 字节小端策略。前 8 字节为 ASCII
`XOSBOOT1`，接下来 4 个 u8 依次为默认槽（0/1）、超时秒数（0–30）、可用槽
位图（1/2/3）、零保留字节。末尾两个 u32 为同目录 `AA64A.ELF`、`AA64B.ELF`
或 `X64A.ELF`、`X64B.ELF` 的 CRC32。缺席槽的 CRC 字段必须为零。
默认槽必须已安装。每个候选先验完整文件，再验对应 ISA 与 PT_LOAD，失败时只尝试
另一个已安装槽一次。两个候选均失败时返回固件。交接后恢复须重新启动并选择备用槽。
CRC 用于发现意外损坏，宿主对照 SHA-256 清单。既有单内核 ESP 缺省读取
`KERNEL.ELF`。损坏的策略不降级到旧布局。PC 可另带 `DASH.ELF` 安装载荷。

## 构建、启动与维护

在仓库根目录运行以下命令。PC 构建条件见[工具链](toolchain.md)，ARM 使用
Clang/LLD。首次启用 GRUB 时取回锁定的 Debian 软件包，此后直接复核本地缓存。

```sh
make boot
make boot_grub
python3 scripts/boot_manager.py inspect build/boot/direct
python3 scripts/boot_manager.py verify build/boot/grub_efi
python3 scripts/boot_manager.py run build/boot/grub_efi --arch aarch64
python3 scripts/boot_manager.py run build/boot/direct --arch x86_64
python3 scripts/boot_manager.py run build/boot/direct --arch x86_64 --bios-iso build/boot/x86_64/xos-install.iso
make smoke_boot
```

直接模式按 A / B 选槽，回车使用默认项，Esc 返回固件。GRUB 菜单支持热键 a / b
和返回固件。超时设为 0 时直接启动默认项。两种模式都可以只构建一种架构，
如 `python3 scripts/boot_manager.py build --arch aarch64 --output build/boot/arm`。
已有构建可用 `pack --inputs build/boot`，输入根目录下每种架构各有一个同名子目录。
默认把 A 复制到 B。用 `--rescue-inputs` 指定另一套构建作为 B 槽。

```sh
python3 scripts/boot_manager.py update build/boot/direct --arch aarch64 \
    --from-build build/aarch64 --activate --output build/boot/candidate
python3 scripts/boot_manager.py select build/boot/candidate --arch aarch64 \
    --default A --seconds 5 --output build/boot/rollback
python3 scripts/boot_manager.py export build/boot/rollback --output build/boot/tree
```

更新只写目标架构的非默认槽。`--activate` 使新槽成为默认项。维护命令先复核原包，
再向不同目录生成新的 `esp.img` 与 `boot.json`。核验检查分区、目录、两份 FAT、
文件布局、架构、段范围、清单和策略。导出写入新目录，适用于已有 ESP 的文件级部署。
GRUB 镜像含独立的 Debian 单体 EFI、版权文本、GPLv3 与对应源码包索引
[grub_efi.json](../config/grub_efi.json)，选择 Debian 包内置的配置目录。
此路径使用未签名 EFI。引导校验覆盖移交以前的故障，内核运行后的回滚由操作者选槽。

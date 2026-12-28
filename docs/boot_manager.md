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

## 构建并启动工作环境

双目标构建需要 [PC 和 ARM 工具链](toolchain.md)。运行 ARM 使用 AAVMF，
运行 PC EFI 使用 OVMF。首次启用 GRUB 时取回并校验锁定的 Debian 软件包，
之后复核本地缓存。以下命令在仓库根目录执行。

```sh
make boot_grub_work
make disk_aarch64
python3 scripts/make_work_disk.py work_disk.img
python3 scripts/boot_manager.py inspect build/boot_work/direct
python3 scripts/boot_manager.py verify build/boot_work/grub_efi
python3 scripts/boot_manager.py run build/boot_work/grub_efi --arch aarch64 --work-disk work_disk_aarch64.img
```

直接 EFI 与 GRUB EFI 使用相同的内核组合。一个架构的两个槽共用该架构的 XOS
加载器，默认均从 A 启动，菜单等待 3 秒。`inspect` 显示各槽构建 ID、内核摘要、
选槽策略和 ESP 成员。`verify` 会从成员逐字节重建 FAT32 并核对整盘。

| 架构 | A 工作槽 | B 恢复槽 |
|---|---|---|
| AArch64 | 受信 Files 服务可访问 PCI 00:02.0 | 禁止工作盘 DMA，进入维护环境 |
| x86-64 | 常规 PC 构建 | `--quiet-demos-on-launch` 构建，关闭启动演示 |

同一个 ESP 可在两种机器上只读使用。ARM 和 PC 的工作盘分别存放各自架构的
`hello.elf` 等程序。ARM 直接进入 `xsh>`，PC 在 `xos64>` 输入 `run`。
一次运行下列一条命令，同步工作盘后用 Ctrl-C 退出。

```sh
python3 scripts/boot_manager.py run build/boot_work/direct --arch aarch64 --work-disk work_disk_aarch64.img
python3 scripts/boot_manager.py run build/boot_work/grub_efi --arch x86_64 --work-disk work_disk.img
python3 scripts/boot_manager.py run build/boot_work/direct --arch x86_64 --work-disk work_disk.img --cpus 4
python3 scripts/boot_manager.py run build/boot_work/direct --arch x86_64 --work-disk work_disk.img --bios-iso build/boot_work/x86_64/xos-install.iso
```

直接模式按 A / B 选槽，回车使用默认项，Esc 返回固件。GRUB 菜单支持热键 a / b
和 `Return to firmware`。实测 edk2 下，直接 EFI 的 Esc 返回固件 Shell，
GRUB 的菜单项返回固件设置界面。超时设为 0 时直接启动默认项。`--bios-iso` 使用指定的 PC 安装 ISO，
走独立 BIOS 路径。ARM 工作槽以 `--trusted-virtio` 显式启用受信 QEMU 配置，
没有 IOMMU 隔离，授权边界见[virt 契约](contracts/aarch64_virt.md)。

## 构建组合与验收

| 命令 | 产物与用途 |
|---|---|
| `make boot` / `make boot_grub` | `build/boot/direct` 与 `build/boot/grub_efi`，各架构 A、B 默认相同，ARM 禁用 DMA |
| `make boot_work` / `make boot_grub_work` | `build/boot_work/` 下的工作包，B 来自 `rescue/` 的独立构建 |
| `make smoke_boot` / `make smoke_boot_work` | 重建对应组合，运行 UEFI 与管理器宿主检查、双架构引导矩阵和 PC BIOS 回归 |
| `make smoke_boot_delivery` | 完整运行 `smoke_boot_work`，再测 4 项 BIOS 完整 ELF 和 13 项安装介质行为 |

`BOOT_WORK` 和 `BOOT_RESCUE` 可分别指定工作构建根目录与恢复来源。
完整复验请选用新目录，例如 `make smoke_boot_delivery BOOT_WORK=build/boot_check`。
完整内核和安装回执分别写入 `identical_kernel/report.json` 和 `payload/report.json`。

矩阵回执位于对应根目录的 `matrix/boot_matrix.json`。`build` 编译 A 槽并打包，
`pack` 复用已有构建。`--inputs` 下每种架构各有一个同名子目录。程序核对 ARM
原生 manifest、PC 的 `uefi_manifest.json` 和内核与 EFI 的配对。`--rescue-inputs`
一次指定两种架构的 B 槽，或用 `--rescue-build ARCH BUILD_DIR` 分别指定。
ARM 构建须有与输入摘要相符的 `native`、`A1` 或 `A0` 阶段标记。
旧 A0 加载器只认识 `KERNEL.ELF`，A0 内核可以交给更新的加载器作为救援槽使用。
PC 内核构建 ID 须与系统来源摘要前 16 个十六进制字符一致。
以下示例构建单一架构，另从现有工作构建选取恢复槽。

```sh
python3 scripts/boot_manager.py build --arch aarch64 --inputs build/boot/arm_only --output build/boot/arm
python3 scripts/boot_manager.py pack --inputs build/boot_work --arch aarch64 --rescue-build aarch64 build/boot_work/rescue/aarch64 --output build/boot/arm_ab
```

## 给 PC 工作盘安装 dash

从 `make boot_grub_work` 的产物开始，用同一批 PC SDK 构建 dash。以下命令生成带有
`DASH.ELF` 的双目标 ESP，另建一张空白 PC 工作盘。在仓库根目录执行。

```sh
D=build/boot_work
python3 scripts/build_dash.py --sdk "$D/x86_64/sdk" --receipt "$D/dash_receipt.json"
DASH=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["elf"])' "$D/dash_receipt.json")
python3 scripts/boot_manager.py pack --inputs "$D" --rescue-inputs "$D/rescue" \
    --mode grub --dash "$DASH" --output "$D/grub_install"
python3 scripts/boot_manager.py verify "$D/grub_install"
python3 scripts/make_work_disk.py "$D/pc_install.img" --size-mib 512
python3 scripts/boot_manager.py run "$D/grub_install" --arch x86_64 --work-disk "$D/pc_install.img"
```

在 `xos64>` 输入 `run`，等到 `[files] dash installed bytes=` 和 `xsh>` 后依次输入
`demo quiet`、`type dash`、`dash -i`。在 `$ ` 提示符执行 `echo XOS`、`exit`。
回到 Xsh 后执行 `sync`，看到 `[files] sync=ok` 后按 Ctrl-C 退出。用原工作包冷启动，
再次运行 `type dash` 和 `dash -i` 即可检查盘上安装结果。

```sh
python3 scripts/boot_manager.py run "$D/grub_efi" --arch x86_64 --work-disk "$D/pc_install.img"
```

直接 EFI 使用 `--mode direct` 打包，冷启动时使用 `"$D/direct"`。ARM 启动时跳过
PC 的可选安装文件，继续使用自己的原生工作盘。
PC 从介质安装时，内置 `boot_install` 通过维护写租约创建受保护目录。安装成功后
`maint-status` 应显示 `owner=0 worker=0 error=0`。已有安装或恢复材料时的处理顺序
见[维护命令](usage/supervisor/maintenance.md)与[载荷契约](contracts/xos_bundle_v1.md)。

## 更新、激活和回滚

从 `make boot` 和 `make aarch64_work` 生成的输入开始，先把受信 ARM 构建写入
非默认槽并激活。下次选择 A 可恢复旧内核。

```sh
python3 scripts/boot_manager.py update build/boot/direct --arch aarch64 \
    --from-build build/aarch64_work --activate --output build/boot/candidate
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

## 根据故障位置恢复

`inspect`、`verify` 和 EFI 模式的 `run` 都先在宿主核对完整引导包。固件选槽和
自动回退发生在 EFI 加载器启动之后。按下表定位问题，再用 `inspect` 核对目标架构
与默认槽。完整串口样例见[双目标验收](reports/aarch64_native/README.md)。

| 观察到的输出 | 操作 |
|---|---|
| 宿主显示 `ESP digest mismatch` 或 `ESP member digest mismatch` | 把同一次打包的 `boot.json` 和 `esp.img` 放回同一目录，或用原始构建重新 `pack` |
| 加载器显示 `uefi_kernel_read`、`uefi_kernel_crc` 或 `uefi_kernel_elf`，随后显示 `fallback` | 核对下一条 `slot=` 和内核的 `build=`。从可验证的原包激活可用槽，再用 `update` 更新故障槽 |
| 加载器显示 `uefi_no_bootable_slot` 或 `uefi_policy_invalid` | 从保留的工作构建与恢复构建重新打包，验证新包后再启动 |
| ARM 进入 `maintenance: persistent recovery required` | 用 `inspect` 检查所选槽的 `storage`。写入工作盘需选 `trusted-virtio` 槽，并提供独立的 `--work-disk` |
| PC 打印 `boot installation incomplete` | 核对前一条载荷或目标文件诊断。摘要冲突时保留原文件，确认来源和工作盘后再安装 |
| 已打印 `[boot] event=kernel_enter` 后内核停止 | 重新启动，从菜单手动选另一个槽，检查失败内核的串口错误和构建 ID |

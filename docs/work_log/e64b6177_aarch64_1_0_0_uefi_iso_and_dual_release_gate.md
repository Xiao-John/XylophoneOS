# e64b6177 · AArch64 1.0.0 UEFI 安装光盘与双架构发行

2026-12-28。正式安装介质并列提供两种 ISA。下载、安装与冷启动见
[发行说明](../releases/1.0.0.md)。两个目标保留各自固件、设备和用户态的实测范围。

## 构建

使用 [Clang、LLD 与 LLVM 工具](../toolchain.md)，输出目录中预先放入
同版本的 PC ISO 和同名 JSON。ARM 构建校验 native virt、trusted Virtio、输入摘要、
ELF、SDK、现有 ESP 和版本，独立编译启动光盘的安装器。双架构验收需安装 QEMU 的
两个系统模拟器、AAVMF 和 Python Pillow。测试目录应为新目录。

```sh
make aarch64_iso RELEASE_MEDIA=build/media
make smoke_release_media RELEASE_MEDIA=build/media MEDIA_TEST_OUTPUT=build/media_results
```

## 介质与验证

UEFI El Torito 目录指向 FAT16 光盘启动区，入口为 `EFI/BOOT/BOOTAA64.EFI`。
安装器在固件内使用 Block I/O 和 PCI I/O，只接受现代 Virtio 块设备
00:02.0、512 字节逻辑扇区和单盘。先检查整个 548 MiB 安装区域，再二次确认，
验证离线载荷 CRC32。工作卷与 ESP 只写入非空前缀，分段刷新、读回，最后写入分区表。
首个分区为 512 MiB FAT32，第二个为 35 MiB ESP，起始处预留 1 MiB。
安装盘可独立启动，仍由 EL0 Files 驱动接管工作盘。中断写入后可能需要重新建盘。

QEMU 11.1.2 TCG、virt-10.0、AAVMF、单核 512 MiB、系统 `87a28ca896e919cf`。
从空盘安装后对照盘上每个区间，移除光驱两次启动，运行原生 hello，
在 Xsh 编辑、保存、同步并读回 `/proof.txt`。无盘、多盘、错误槽、小盘、安装区末尾占用、
两次确认分别取消和破坏载荷共 8 组拒绝路径通过。存在目标盘时对比了测试前后的全盘 SHA-256。
PC 桌面另测 Virtio 和 IDE；测试汇总由 `tests/release_media_guest.py` 在两组都完成后写出。

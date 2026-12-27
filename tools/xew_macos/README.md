<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XEW · XOS Everywhere

在 Apple Silicon Mac 的终端里运行 AArch64 XOS。后端为 Apple Virtualization.framework，
使用 1 个虚拟 CPU、512 MiB 内存、UEFI、Virtio 控制台和独立工作盘。

## 第一次启动

在仓库根目录准备 Python 3.11+、Swift 6、macOS SDK、codesign 和
[交叉工具链](../../docs/toolchain.md#xew-apple-silicon)。Swift 包的最低目标为 macOS 13，
实测系统为 macOS 27.3。运行以下命令。

```sh
make run_xew
```

首次构建会签名本地宿主程序，然后创建默认实例。见到 `xsh>` 后试试这些命令。

```text
demo quiet
ps
exec demo hello world
exec-file hello.elf
ls
sync
```

`demo` 返回 42，`hello.elf` 输出 `hello from file`。等待 `[files] sync=ok`，
再按 **Ctrl-]** 强制停止 VM，退出码为 130。SIGTERM 停止返回 143。
宿主把这两种情况都记作 `forced_stop sync=unconfirmed`。Xsh 的同步结果单独见客体输出。
Ctrl-C、Escape 和普通输入交给客体。宿主退出时恢复终端设置。

以后直接运行 `build/xew`，只重新构建时使用 `make xew`。
`make smoke_xew` 使用一次性实例执行固件、队列、交互、SDK 与持久化验收，
日志写入 `build/xew_guest/checks_*/`。

## 实例

默认目录为 `~/Library/Application Support/XEW/default`，其下保存 `machine.id`、
`efi.store` 和稀疏的 512 MiB FAT32 `work.img`。实例独立于可重建的
`build/xew_guest`。新实例目录必须尚不存在。现有目录缺少文件时会报错。
可用环境变量指定其他实例和系统目录。

```sh
XEW_INSTANCE="$HOME/xew-lab" build/xew
XEW_INSTANCE="$HOME/xew-lab" build/xew validate
XEW_SYSTEM="$PWD/build/xew_guest" build/xew
```

`validate` 检查现有文件和 VZ 配置。同一机器标识同时只能运行一个实例。
交互模式 stdout 传递客体字节，stderr 输出宿主事件。管道输入保留控制字节，
通过进程信号停止。独立路径模式仍可手动配置。

```text
xew init <efi_variables> <machine_id>
xew validate <efi_esp> <efi_variables> <machine_id> <work_disk>
xew run <efi_esp> <efi_variables> <machine_id> <work_disk>
```

`init` 只创建机器标识与 EFI 变量。工作盘可用
`python3 scripts/make_work_disk.py work_disk_xew.img --size-mib 512` 创建。
使用 `build/xew_guest/xos-uefi-esp.img` 作为只读 ESP。运行时工作盘由 VZ 持有。
调试单独的 Swift 宿主可运行 `sh scripts/build_xew_macos.sh`，脚本将签名后路径写到 stdout。

[接口契约](../../docs/contracts/apple_virtualization.md) ·
[实机证据](../../docs/reports/xew_apple_vz/README.md)

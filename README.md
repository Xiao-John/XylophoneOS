# XylophoneOS / XOS

给自己和朋友玩的独立操作系统，采用受限 C++ 微内核。x86-64 支持 BIOS 和 UEFI 启动，
可在系统内编辑、保存、编译和运行程序。AArch64 可在 QEMU virt 上启动 Xsh，读写工作盘并运行原生静态程序。
两种架构共用一套支持直接 EFI 和 GRUB EFI 的 A/B 引导管理器。

## XOS 1.0.0

从[发行页](https://github.com/Xiao-John/XylophoneOS/releases/tag/v1.0.0)下载适合自己环境的安装介质。

- **AArch64 虚拟机**　把 `XOS-1.0.0-aarch64.iso` 挂到 SCSI 光驱，用 UEFI 安装原生 Xsh 和持久工作盘。
- **x86-64 虚拟机**　把 `XOS-1.0.0-x86_64.iso` 挂到光驱，用传统 BIOS 从光盘启动。
  准备一块空盘，按提示检查并确认安装。移除光盘后，硬盘直接启动 Mobius Qt 桌面。
- **Apple Silicon Mac**　安装 `XEW-1.0.0-arm64.pkg`，在终端运行 `xew`。
  安装包包含原生 AArch64 XOS 1.0.0、工作盘模板和 SDK。

[安装步骤、虚拟机参数与版本说明](docs/releases/1.0.0.md)

## SDK 预发布

[xos-sdk-glibc-preview-4](https://github.com/Xiao-John/XylophoneOS/releases/tag/xos-sdk-glibc-preview-4)
面向 x86-64 Linux，默认构建静态 glibc 2.44 C/C++ 应用。下载该页的二进制包、源码包、
回执和 `SHA256SUMS`，宿主安装 Bubblewrap 和 zstd 后，在下载目录执行以下命令。

```sh
sha256sum -c SHA256SUMS
tar --zstd -xf xos-sdk-glibc-preview-4-linux-x86_64.tar.zst
mkdir consumer
./xos-sdk-glibc-preview-4-linux-x86_64/xos-sdk --workdir consumer xos-sdk-smoke
```

详见[应用开发示例](docs/releases/glibc_host_sdk.md)。旧 newlib 工具链仍可从
[Preview 2](https://github.com/Xiao-John/XylophoneOS/releases/tag/xos-sdk-preview-2) 获取。
开发者可直接跳到[从源码构建](#从源码构建)。

## 历史发行 0.0.2-1103

[XylophoneOS Revival version 0.0.2-1103](https://github.com/Xiao-John/XylophoneOS/releases/tag/v0.0.2-1103)

含 **Qt 6.8.3 静态工具链资产**（`…_qt6_static.tar.gz`）与完整用户态 SDK 开发包。

下载 images 包和 SDK，安装 Python 3 与 QEMU 后：

```sh
python3 launch.py
```

在 `xos64>` 输入 `run` 进入 Xshell；`dash -i` 进入 dash，`python3` 进入交互式
CPython。install ISO 首次启动会自动把 dash 安装到工作盘，新工作盘本身不预装
dash。

本次发行包含：

- 64 位内核、多任务、进程隔离、单核多线程与用户态 supervisor/files。
- 可启动 install ISO；FAT32 工作盘、目录、编辑、保存和重启恢复。
- xsh 与 dash：流水线、子 Shell、命令替换、Here-document、exec 和 Make。
- 原生 `x86_64-elf-gcc` / `x86_64-elf-g++`、GNU Binutils、Make（命令带 `x86_64-elf-` 前缀）；XOS 内编译运行 C / C++。
- CPython 3.14：交互终端、线程、JSON、zlib / gzip / ZIP 和离线 Python 包。
- xypm 离线包管理与独立 C / C++ SDK。

发行说明见 [0.0.2-1103](docs/releases/0.0.2-1103.md)，构建与验收证据见
[docs/project_overview.md](docs/project_overview.md)。
历史版本：[0.0.1-1026](docs/releases/0.0.1-1026.md)、[0.0.1-1024](docs/releases/0.0.1-1024.md)。
发版流程见 [playbook](docs/releases/playbook.md)。

## 从源码构建

开发前读 [开发纪律](docs/Discipline.md)、[当前状态](docs/state.md)和
[项目宪法与当前登记](docs/xos_plan.md)。

```sh
make build        # kernel、file-backed ISO（xos-install.iso）、SDK 与 manifest
make dash         # 构建 dash
make install-iso  # 构建带 dash payload 的 install ISO
make license-audit
make smoke        # 串行跑既有回归与许可材料检查
make disk         # 首次创建 FAT32 工作盘
make run          # 启动 install ISO（需要已有工作盘）
make run_file     # 启动无 dash payload 的 file-backed ISO
make clean        # 只删除 build/（含验证产物）
```

PC 的 `make build`、`make run` 和发行候选默认使用受信 QEMU 的现代 Virtio 工作盘
（PCI 00:06.0，实例 49，DMA 未经 IOMMU 重映射）。已有 FAT 工作盘可以直接复用。
需要 ATA 时运行 `make run WORK_DISK_BACKEND=ata`。启动器按镜像清单连接工作盘。
设备管理命令见 [driver](docs/usage/supervisor/driver.md)。

工具链默认使用已准备的 `x86_64-elf` GCC/G++ 16.2.0 和 NASM；可用
`make smoke NASM=... QEMU=...` 覆盖路径。镜像只读、网络关闭，不安装到宿主磁盘。

### 在 Apple Silicon Mac 上使用 XEW

`make package_xew` 生成 [XOS Everywhere 独立包](tools/xew_macos/README.md#使用独立包)
`build/xew_apple_silicon.zip`。解压后进入 `xew_apple_silicon` 目录，然后在 macOS 终端执行以下命令。

```sh
./xew start
./xew exec hello
./xew stop
```

`hello` 输出 `hello from file`。新实例还可以用
`printf '来自 macOS\n' | ./xew exec -i cat` 把管道内容传给 XOS 程序。
默认按宿主活动核心数和四分之一内存启动，支持同进程多线程并行。常驻实例空闲 5 秒后通过 Virtio balloon 尝试缩至 512 MiB 再暂停，收到命令时恢复工作容量。
用 `./xew memory` 查询，`./xew memory 2048` 在线调整至 2 GiB。收到 macOS 内存压力警告后，空闲一秒就尝试缩容。严重压力下空闲实例会同步停机。用 `XEW_MEMORY_PRESSURE=balloon` 可保留实例。[回收与压力实测](docs/reports/xew_pressure/README.md)
可用 `XEW_CPUS=8 XEW_MEMORY_MIB=4096 ./xew start` 指定八核、4 GiB。
在 Xsh 中用 `spawn-file` 启动多个进程并行计算。
想在停机前进入同一台 VM，运行 `./xew attach`。
在 `xsh>` 下试试 `exec demo hello world`，按 Ctrl-] 回到 macOS，
再运行 `./xew` 可接回刚才的 Xsh。用 `./xew import` 和 `./xew export` 交换文件。

从源码运行可用 `make xew` 构建，随后用 `build/xew` 替换以上命令中的 `./xew`。
没有常驻实例时，`build/xew` 直接启动独占 Xsh。这时先执行 `sync`，
看到 `[files] sync=ok` 后再按 Ctrl-] 停机。
[安装、工作盘与命令](tools/xew_macos/README.md) · [Apple 实机验收](docs/reports/xew_resident/README.md) ·
[独立包验收](docs/reports/xew_package/README.md) · [终端接入实测](docs/reports/xew_console/README.md)

### AArch64 virt 与统一引导

安装 Python 3.11+、Clang、LLD、`llvm-ar`、`llvm-objcopy`、QEMU 和 AAVMF，
在仓库根目录运行 `make run_aarch64_work`。首次运行会创建独立的 512 MiB
稀疏 FAT32 工作盘 `work_disk_aarch64.img`。后续启动复用这张盘。
看到 `xsh>` 后可以依次输入以下命令。

```text
demo quiet
ps
ls
exec-file hello.elf
sync
```

`hello.elf` 应输出 `hello from file`。同步完成后按 Ctrl-C 退出 QEMU。
用 `AARCH64_WORK_DISK=另一个路径` 选择自己的 ARM 工作盘。
工作盘模式在单核 `virt-10.0` 上只向初始 Files 服务授予 Virtio 块设备的 DMA 权限。
默认 `make run_aarch64` 启动恢复环境，禁用工作盘 DMA。

```sh
make smoke_aarch64_native  # 两种 ARM 配置、独立 SDK、用户程序和冷启动
make boot_grub_work        # 构建双架构直接 EFI 和 GRUB EFI 工作包
make smoke_boot_work       # 四个独立槽位、故障回退和 PC BIOS 回归
make smoke_boot_delivery   # 完整复验，另含 BIOS 完整 ELF 和安装介质测试，选用新输出目录
```

双架构构建还需要 [PC 工具链](docs/toolchain.md)。参见
[编译并导入 ARM 程序](docs/e04_loader_sdk.md#在-aarch64-工作盘上运行独立程序)、
[引导管理](docs/boot_manager.md)和[移植验收](docs/plans/aarch64.md)。

## 稳定版系统能力

BIOS 启动后进入 x86-64 C++ 内核：E820 物理页管理、异常处理、串口控制台、
ring3 用户任务、每任务地址空间、PIT 抢占、IPC、用户故障隔离、资源回收，
以及用户态 `xsh> ` 监督终端。输入 `run` 启动演示任务，随后由 supervisor 接管。

- supervisor：`ps`、`kill`、`images`、`exec`、`spawn`、`wait`、`stats`、
  `elftest` 等；文件命令 `ls`、`cat`、`stat`、`rm`、`edit`、`sync`、
  `exec-file`。
- xsh 是原生入口；dash 是可选 POSIX shell。dash C1–C3 已通过管道、子 Shell、
  命令替换、Here-document、exec 与 Make 的受限 gate。
- 客体内可直接使用 `x86_64-elf-gcc/g++`、`make`、`make -B` 和静态 SDK。
- CPython 支持基础 REPL、`input()`、线程、JSON、zlib/gzip/ZIP 和离线 wheel。
- xypm 当前提供宿主候选盘 install/upgrade/remove、归属校验和客体只读查询；
  完整客体维护事务、仓库和签名仍在后续阶段。

命令逐条说明见 [命令使用手册](docs/usage/index.md)，用户程序开发见
[给朋友的快速开始](docs/friend_user_program_quickstart.md)。

## 稳定版已知边界

- 仅 BIOS/QEMU x86-64；UEFI、SMP、完整 POSIX 尚未完成；QML/Quick 未实现。
- dash 不是完整 POSIX shell：后台/信号/终端语义仍有限。
- CPython 没有安全熵、墙钟、socket/TLS、fork/subprocess 等完整 POSIX 能力。
- xypm P2 写入事务/P3 仓库仍未完整交付；签名不等于沙箱。
- 旧全量压力与部分历史回归未在本发行重跑；未跑项不会被写成通过。
- Qt 6.8.3 静态库**已随 0.0.2-1103 发行**（`qt6_static` 资产）；QML/Quick 未实现。见 [REDISTRIBUTION](src/ports/qt6/REDISTRIBUTION.md)
  与 [许可证管理](docs/licensing.md)。

## 文档与许可

- [文档索引](docs/README.md)
- [架构、启动与内存边界](docs/architecture_and_boot.md)
- [线程实现与验收](docs/implementation/threads.md)
- [独立应用与包管理](docs/plans/packages.md)
- [CPython 移植计划](docs/plans/cpython.md)
- [发行与源码材料](docs/releases/source_materials.md)

自迁移提交起，XOS 有权授权的自研部分采用 MIT + NO CLAUDE License 1.0，
SPDX 标识为 `LicenseRef-MITNC-1.0`。项目以 source-available 方式提供源码。
历史 MIT、Apache-2.0 授权继续有效，第三方和 GNU 派生部分遵循各自条款。
详见 [许可证管理](docs/licensing.md)、[迁移记录](docs/license_migration.md) 和 [NOTICE](NOTICE)。

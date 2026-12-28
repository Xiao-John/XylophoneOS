# 工具链与构建入口

2026-10-27。构建输入以config/toolchain.json、config/x86_64_bios.json与实际manifest为准。
固定目标x86_64-elf、GCC/G++16.2.0、Binutils2.47（版本串2.47.20260726）、NASM3.02、
QEMU11.1.3。宿主交叉工具、XOS原生Seed、目标运行库和原生重建是不同产物。

## x86-64 普通系统构建

```sh
make build
python3 scripts/build.py --output-dir build/<task>/system
```

普通构建不下载或重编整个GNU工具链，导出匹配SDK/用户ELF、带符号kernel、镜像和manifest。
新系统输出放build/私有子目录，保留旧资格；共享build排他，禁止根目录清理。
默认运行路径为file-backed安装ISO；legacy软盘/embedded ISO仅在其预算内生成。
已有工作盘不自动迁移；make disk不预装dash，安装ISO携带dash供首次启动安装。

scripts/toolchain.py核工具版本、target与实际as/ld路径；构建进程绑定交叉工具，不把该环境
泄漏给宿主Clang。manifest记录源码/配置、完整命令、工具可执行文件哈希、布局/符号与产物。
同版本字符串不等于同二进制。只验证同宿主同输入重建时，不声称跨宿主逐字节可复现。

## XEW Apple Silicon

沿用下节的 Python、Clang 交叉工具和 LLD。在 Apple Silicon Mac 上还需要
Swift 6、macOS SDK、Virtualization.framework 与 codesign。运行 `make xew` 构建
`build/xew`、`build/xew_guest/` 下的成套固件、内核、原生 SDK、ESP 与稀疏工作盘模板。
`make run_xew` 启动交互 Xsh，`build/xew start` 启动常驻命令实例。
工作盘上的 `/xew/cat` 用导出的 SDK 另行编译，可用
`printf 'XOS\n' | build/xew exec -i cat` 检查双向字节。
常驻后用 `build/xew attach` 接入同一代 Xsh，Ctrl-] 断开，`build/xew stop` 同步停机。
`make package_xew` 进一步校验构建回执、签名、虚拟化权限与 SDK 配对，将宿主、只读 ESP、
初始盘数据、原生 SDK、示例和许可打包为 `build/xew_apple_silicon.zip`。
本地包采用 ad hoc 签名。在解压目录中可直接执行 `./xew start`、`./xew exec hello`
和 `./xew stop`。仅重编译示例时才需要包外的 Python、Clang 和 LLD。
`make smoke_xew` 校验独立路径重建和 SDK 清单，在临时实例上复测交互、常驻终端重连与两种命令模式，
并用 macOS `ditto` 将 ZIP 解到源码树外，核对首次工作盘、SDK 编译、运行及冷启动读回。
多核验收使用 `python3 tests/xew_smp.py --output build/xew_smp_checks`，输出须指向新目录。
脚本通过独立 SDK 编译定量计算程序，验证资源配置、内存页数、各核进入 EL0、
跨进程并行、时钟和回收。用 `--cpus 1 2 3 4 4 1` 重复两端配置。
只构建客体可调用 `python3 scripts/build_aarch64.py --platform apple_vz --trusted-virtio`。
配置和使用见 [XEW](../tools/xew_macos/README.md)。

## AArch64 virt 原生构建

`scripts/build_aarch64.py` 使用 Python 3.11+、Clang 的 `aarch64-none-elf` 目标、
集成汇编器、`llvm-ar`、`llvm-objcopy` 和 GNU 风格的 `ld.lld`。可用 `CLANG`、
`AARCH64_LD` 指定编译器和链接器。找不到独立 LLD 时，构建器还会尝试已安装的
Rust 主机工具链中的 `rust-lld -flavor gnu`。内核和固件的 C++ 编译只使用通用寄存器，
异常入口用汇编保存和恢复用户 SIMD 现场。内核保留 DWARF 调试信息，源码根目录映射
为 `.`，生成头文件的临时目录映射为 `./generated`。运行需要 `qemu-system-aarch64` 和 AAVMF 的
`edk2-aarch64-code.fd`，分别可用 `QEMU_AARCH64` 和 `AAVMF_CODE` 指定。

```sh
make aarch64
make smoke_aarch64
make run_aarch64
make run_aarch64_work
make smoke_aarch64_native
```

默认目录 `build/aarch64/` 存放带符号的 `kernel.elf`、`BOOTAA64.EFI`、
只读启动盘 `xos-uefi-esp.img` 和可搬移的 `sdk/`。`manifest.json` 记录实际依赖、
构建选项、命令、工具与产物摘要。`sdk/manifest.json` 另列用户 ABI 和文件清单。
构建、单盘启动和启动检查都接受 `--build-dir`。`make smoke_aarch64` 先运行双目标
UEFI 宿主检查，再验证正常启动、错误架构和内核数据损坏，回执名为 `boot_smoke.json`。

`make aarch64_work` 等价于用 `--trusted-virtio` 构建到 `build/aarch64_work/`。
`make run_aarch64_work` 首次创建 `work_disk_aarch64.img`，挂到 PCI 00:02.0。
用 `AARCH64_WORK_BUILD` 和 `AARCH64_WORK_DISK` 覆盖这两个路径。工作盘与 ESP 分离。
`make smoke_aarch64_native` 同时检验默认与受信构建，在独立临时目录中复建受信系统，
按字节核对包含调试信息的内核、EFI、ESP、用户程序和清单，并在临时盘上运行
[独立 SDK 程序](e04_loader_sdk.md#在-aarch64-工作盘上运行独立程序)，检查同步和冷启动。

## 双目标引导与 GRUB

`make boot` 生成直接 EFI 包，`make boot_grub` 另生成 GRUB EFI 包。
`make boot_grub_work` 使用两个架构各自的工作与恢复构建。首次启用 GRUB 时须取回
`config/grub_efi.json` 锁定的 Debian 包，后续可复用已核验的缓存。
`make smoke_boot_work` 串行构建、验证宿主策略，再用 AAVMF、OVMF 和 PC BIOS 启动。
`make smoke_boot_delivery` 继续检查完整内核与实际 PC 安装。该目标还使用
仓库中锁定的 dash 上游压缩包、补丁、构建宿主的 C 编译器和 PC SDK。
命令、目录结构、单架构替换和回滚见[引导管理](boot_manager.md)。

## Seed与SDK

- C/C++原生Seed、运行库输入、安装布局和受限验收见[E08](e08.md)。原始Seed不覆盖，
  派生/relink从实际receipt取输入，GCC执行依赖与自举构建依赖分别审计。
- 普通newlib SDK由scripts/user_build.py产生；线程SDK由scripts/build_threading_sdk.py
  独立导出。静态CRT/ABI/profile要匹配，不拿宿主库/头补目标链接。
- NASM处理手写架构汇编，GCC生成汇编由GNU as处理；宿主生成器与XOS程序执行地分开。
- 目标C++已具受限异常/RTTI/TLS/标准库等专项证据；内核仍无libc/libstdc++且禁异常/RTTI，
  两个语言/运行库面不能互相套用。源码边界见[受限C++](cpp_subset.md)。

## 测试、调试与分发

按本次改动运行相关探针，不因文档或元数据变化重复旧全量/压力。通用源跨 ISA 编译与
AArch64 实际固件启动、EL0 运行和工作盘读写分别验证。详细结果和未运行项进入专项回执，旧报告不改绑新源码。

make debug/LLDB入口与config/debug_kernel.lldb用于带符号目标调试；调试器在64位入口后
核对寄存器/符号，复位时16位固件反汇编不作内核执行证据。终端/监督保留救援能力。

SDK/发行打包必须核system manifest、完整文件/目录/哈希、配置与运行库来源；输入与实际
拷贝/成品绑定，不复用旧staging。许可、源码、符号与发行镜像可对应；见[许可](licensing.md)
和[发行/审计摘要](history/delivery_audit.md)。系统内重建与编译器自举均尚未验收。

## 固定工具链搬迁与候选构建（2026-11-12）

现有固定 Linux 工具链可以通过 `scripts/bootstrap_toolchain.py export` 产出
可迁移的 tar.xz；`restore` 在一个新目录恢复它。导出和恢复均核 GCC/target、实际
as/ld、NASM、QEMU 与 `config/toolchain.json`，归档成员逐项核哈希/模式/相对链接，
恢复后再次验证实际新路径。不会从网络选一个“最新”版本替换锁。

```sh
python3 scripts/bootstrap_toolchain.py export --prefix "$XOS_TOOLCHAIN_ROOT" --output build/toolchain.tar.xz
python3 scripts/bootstrap_toolchain.py restore --bundle build/toolchain.tar.xz --sha256 "$XOS_TOOLCHAIN_SHA256" --prefix "$XOS_NEW_TOOLCHAIN_ROOT"
source "$XOS_NEW_TOOLCHAIN_ROOT/activate.sh"
make candidate CANDIDATE_OUTPUT=build/candidates/my_revision
```

`XOS_TOOLCHAIN_ROOT` 是现有受信工具前缀，`XOS_NEW_TOOLCHAIN_ROOT` 必须尚不存在；
`XOS_TOOLCHAIN_SHA256` 取导出回执或受信传输记录，不能取自未经核对的同名下载。
没有这一工具前缀或归档时，脚本不能凭空恢复二进制。

`candidate` 按顺序构建 system、同次 dash、install ISO、许可证/归档来源检查，
随后按 system manifest 复制产物到新候选目录。dash 使用明确回执，避免按 mtime
捡旧缓存。任一步失败停止，记录失败日志；不会把旧产物写成成功候选。默认不运行 guest，
完成状态为 `built_unverified`，`--guest` 才调用已有 `make smoke`。
可以在 `CANDIDATE_ARGS` 传入 `--newlib-archive <verified archive> --gcc-source <GCC tree>`
顺序构建完整线程 C++ SDK；每个新归档必须带来源清单。

本次环境缺 NASM/固定交叉工具链/QEMU，候选命令实际停在第一步并留下失败回执；
没有生成新系统镜像、固定 SDK、发布包或 guest 合格标记。发布流水线也拒绝覆盖旧冻结目录。

# 188cec61 AArch64 A0 UEFI virt 启动与共享内核入口

2026-12-25。本地分支 `codex/aarch64_uefi_a0` 从 `f11c4a6db5a340673a2af394764c7f6ccf4525ec`
承接[双目标修订与 x86-64 UEFI](a1e4f8c2_constitution_v18_and_x86_64_uefi_boot.md) 的 A0。
验收终点为共享 `kernel_main` 完成启动检查，EL1 自有映射生效，PL011 报告 A0 并等待中断。

## 实现与边界

- `src/boot/uefi/` 复用文件读取、ELF 装载、内存图与退出固件服务的流程。架构各自选择
  ELF machine、地址上界及移交。AArch64 只用既有 64 字节 `boot_info` v1，x0 传头、
  x1 传内存图。PC 继续用 v3。启动信息布局、用户 ABI 和 syscall 分配均沿用原登记。
- `src/kernel/arch/aarch64/` 接管 EL1 向量、16 KiB 栈、BSS、TTBR0 和页权限。
  `src/kernel/platform/virt/` 提供有界 PL011 发送和 A0 检查。`core/kernel_main.cpp`
  统一调用原有 `validate_boot_info` 及数据检查，再进入链接选定的后续启动过程。
  PC 专属显示探测和既有 E04 启动顺序收在 `platform/pc/`。C26 串口例外、页表和
  交接边界见[启动契约](../architecture_and_boot.md)。
- 共享 ELF 检查修正了空内存段带文件字节时首轮跳过、次轮仍复制的问题，并在分配前拒绝
  错位程序头、非幂次对齐和不一致偏移。内存图拒绝截断、未对齐、空页描述符、异常长度
  和不支持的版本。原 PC 装载上界保留，virt 内核使用独立 2 MiB 窗口。
- `scripts/build_aarch64.py` 显式列出核心与目标文件，用 Clang 集成汇编器和 LLD 生成
  ARM64 PE32+ 及内核 ELF。`scripts/run_aarch64.py` 让 AAVMF 从只读 ESP 启动。
  `tests/uefi_host.py`、`tests/fixtures/uefi/`、`tests/uefi_boot_smoke.py` 与
  `tests/aarch64_boot_smoke.py` 覆盖宿主和实际固件。Makefile、README、工具链、
  架构说明与宪法第二部分同步入口和实测范围。

## 构建和运行

宿主为 macOS arm64，Python 3.12.15，Clang 23.1.8，LLD 23.1.1（来自本机
`rust-lld -flavor gnu`），QEMU 11.1.2 TCG，AAVMF `edk2-stable202408-prebuilt.qemu.org`。
固定 `virt-10.0`、Cortex-A57、1 CPU、512 MiB，关闭虚拟化扩展和安全扩展。
本机 QEMU 版本与 x86 主线工具锁的 11.1.3 有差异。

```sh
make smoke_aarch64
shasum -a 256 build/aarch64/{kernel.elf,BOOTAA64.EFI,xos-uefi-esp.img,manifest.json} > build/aarch64/rebuild.sha256
make aarch64
shasum -a 256 -c build/aarch64/rebuild.sha256
```

构建号 `d6dcdd64d9809a90`。同机复建上述四项逐字节一致。25 项构建输入与提交暂存内容一致。
`llvm-readobj` 确认 EFI machine 为 `0xAA64`，子系统为 EFI application。内核入口
`0x42000000`，三个 PT_LOAD 依次 RX、R、RW，内存末端 `0x42010000`。
内核与引导器 ELF 均无未定义符号。构建清单、ESP 与串口原始记录在 `build/aarch64/`。

| 产物 | SHA-256 |
|---|---|
| kernel.elf | `d54880fa575a7111155c14092f9d3d3e9f8d1a64bc7efbbca6357c0b772c3a7e` |
| BOOTAA64.EFI | `e94a04e51b3def6eb740dd789e85e39062492b9aa71a9e044ff27cf05fefc624` |
| xos-uefi-esp.img | `45c9894c10c34bbaa389d731c9a4f3f68047edce7d4d0fc6a7ca7ec7dc034f2c` |

## 检查结果

双架构 ELF 宿主检查各 21 项和内存图检查通过。每个客体以原始 EFI 应用启动，
反例仅修改临时 ESP 中的内核。测试先核对清单、重新打包比对并验证固件和客体标记顺序。

| 客体 | 实际结果 |
|---|---|
| A0 | AAVMF 进入 XOS，收到 11 段规范化内存，BSS 和数据检查通过。活动页表、WXN、实际 EL1 读写翻译、EL0 读取拒绝、保护页和零页检查通过，输出 `[boot] result=ready stage=A0`。 |
| wrong_machine | 只改 e_machine 为 62，UEFI 输出 `BOOT_ERROR: uefi_kernel_elf`，回到固件，未交接内核。 |
| corrupt_data | 只翻转 .data 中初始化探针的一位，进入相同构建号的共享内核后报告 `[boot] result=failed reason=data_corrupt`，未到达 ready。 |

AAVMF 在选择启动项前打印 ArmTrngLib、TPM 和部分固件模块初始化诊断。三次均进入
XOS 加载器，随机数与 TPM 功能未验。执行限制检查依据活动页表位与 WXN，未触发取指故障。
详见 [AArch64 构建与运行摘要](../reports/aarch64_a0/aarch64.json) 和
[三次串口输出](../reports/aarch64_a0/aarch64_serial.json)。

## PC 共用路径回归

```sh
python3 scripts/build.py --output-dir build/aarch64/pc_regression
python3 scripts/build_uefi.py --build-dir build/aarch64/pc_regression
python3 build/aarch64/check_pc.py
python3 scripts/license_audit.py --build build/aarch64/pc_regression
python3 scripts/license_audit.py --repository-only
python3 tests/license_policy_host.py
python3 tests/mitnc_materials_host.py
python3 tests/report_manifest_check.py
```

PC 使用 GCC 16.2.0、Binutils 2.47.20260726、NASM 3.02，构建号 `c349f5a1c926941a`。
本地临时驱动 `check_pc.py` 通过 `scripts/run_qemu.py` 的 `qemu_command` 分别选择
BIOS ISO 1 CPU、OVMF ESP 1 / 4 CPU，为各自创建 512 MiB 稀疏 FAT32 工作盘。三次均
到达 E04，依次执行 `run`、`demo quiet`、`exec-file hello.elf`、`sync`，核对
online 数量、`hello from file` 和 `[files] sync=ok`。BIOS 使用剥离调试信息的
`kernel_boot.elf`，OVMF 使用 `kernel.elf`。两者的三个 PT_LOAD 地址、长度、权限和
文件内容一致。见 [PC 摘要](../reports/aarch64_a0/pc.json) 与
[PC 串口输出](../reports/aarch64_a0/pc_serial.json)。串口 JSON 按行保留换行和控制字符，
六份逐一拼接后与原始捕获字节一致。

许可材料 14 项、仓库 2602 个来源和 12 项策略用例通过，既有 Vim 发行审阅项仍在登记。
[本组平铺清单](../reports/aarch64_a0/manifest.json) 通过独立检查。全仓报告检查返回失败，
12 个未变动的历史目录合计 19 条格式或路径/摘要问题，见本地 `build/aarch64/reports_check.json`。
本轮未跑完整 x86 回归、实机、EL2、SMP ARM、调度、EL0 程序或 Xsh 的 ARM 版本。

## 下一步建议

在当前独立 ARM 镜像上加入可诊断的 EL1 同步异常入口，分别触发只读写入、禁止执行和
栈保护页访问，记录 ESR、FAR、ELR。随后再扩展已验证 RAM 的内核映射并接入共享物理页分配器。

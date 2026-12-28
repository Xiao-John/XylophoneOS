# 宪法 v1.8 修订与 x86-64 UEFI（OVMF）引导落地

日期：2026-12-25 · 分支：`codex/constitution-v18-aarch64-uefi`

## 1. 任务范围、已完成行为与修改文件

- **宪法 v1.8 修订（经用户明确确认）**：
  - [docs/xos_plan.md](../xos_plan.md)：修订 C02 与 C23，正式确立 x86-64 与 AArch64 双目标 ISA，将 UEFI 确立为双架构统一引导方向（保留既有 BIOS 基线直至 UEFI 完整替代验收完成），同步更新 D04。
  - [docs/Discipline.md](../Discipline.md) 与 [docs/state.md](../state.md)：同步双目标 ISA 边界与宪法版本号 v1.8。
- **x86-64 UEFI 引导器（内核零修改）**：
  - `src/boot/uefi/uefi_types.hpp`：最小 freestanding UEFI 2.x ABI 定义（`XOS_EFI_API` 在 x86-64 上使用 `ms_abi`，为 AArch64 复用预留）。
  - `src/boot/uefi/memory_map.hpp`：架构无关的 UEFI Memory Map 规范化与归并器（保守优先级合并重叠、归并相邻同类区间至 `≤ 64` 项）。
  - `src/boot/uefi/elf_loader.hpp`：架构无关的 ELF64 `ET_EXEC` `PT_LOAD` 校验与 W^X 装载器。
  - `src/boot/uefi/acpi_tables.hpp`：从 UEFI Configuration Table 解析 ACPI 2.0/1.0 RSDP、XSDT/RSDT 与 MADT，填充 `boot_cpu_topology`（DMAR 存在时暂标 status=2）。
  - `src/boot/uefi/arch_x86_64.hpp` 与 `src/boot/uefi/uefi_x86_64.ld`：在 `< 0x90000` 低端内存分配初始 4 级页表、启动数据页与 CR3 切换跳板；按 `PT_LOAD` 权限建立 W^X / NX 映射并保留 `0x7000` RW 供 AP trampoline 使用，启用 `EFER.NXE` 与 `CR0.WP` 后按 SysV AMD64 约定跳入 `kernel_entry`。
  - `src/boot/uefi/efi_main.cpp`：读取 `\KERNEL.ELF` 与可选 `\DASH.ELF`，配置 GOP `800x600x32`（`XRGB8888`），执行 `ExitBootServices` 重试循环后移交内核。
- **构建、运行与验收脚本**：
  - `scripts/elf_to_efi.py`：确定性 ELF64 → PE32+ `EFI_APPLICATION` 转换器（支持 `EM_X86_64` 与 `EM_AARCH64`，校验重定位类型并生成 `.reloc`）。
  - `scripts/build_uefi.py`：使用 Homebrew LLVM `clang --target=x86_64-none-elf` + `x86_64-elf-ld` 构建 `build/BOOTX64.EFI`，并生成纯 Python FAT32 ESP 镜像 `build/xos-uefi-esp.img`。
  - `scripts/run_qemu.py`、`Makefile`：新增 `--uefi`、`make uefi`、`make run_uefi`。
  - `tests/uefi_boot_smoke.py`：宿主内存图规范化单测 + OVMF 单核/4 核 SMP 实机客体验收。
  - [docs/architecture_and_boot.md](../architecture_and_boot.md)：更新 UEFI 落地现状与边界。

## 2. 本组选择与原因

- `src/boot/uefi/` 将协议、内存图规范化、ELF 装载与 ACPI 解析写成架构无关 C++，仅将页表与跳转收口在 `arch_x86_64.hpp`，便于后续 AArch64 UEFI（`BOOTAA64.EFI`）直接复用。
- 采用 `clang --target=x86_64-none-elf` + `x86_64-elf-ld` + `scripts/elf_to_efi.py` 生成 PE32+，避免额外 `lld-link` / `mtools` 依赖，并同时支持 AArch64 `0xAA64` 目标。
- 不修改内核核心源码，严格满足 `architecture_and_boot.md` 规定的“BIOS 与 OVMF 启动同一份 `kernel.elf` 哈希”。

## 3. 实际执行的命令、工具与产物

- 编译器：Homebrew `clang` 23.1.8、`x86_64-elf-ld`（Binutils 2.47）、QEMU `qemu-system-x86_64` + OVMF `edk2-x86_64-code.fd`。
- 产物：
  - `build/BOOTX64.EFI`（10240 bytes）
  - `build/xos-uefi-esp.img`（37748736 bytes，MBR 0xEF FAT32 ESP）
  - `build/kernel.elf`（build `40aa06df788ca20d`，SHA-256：`6cc607cf160295d1bf624bc4e699d11ef801f10ded5636a92dd37a38316a856a`，与 BIOS 启动完全一致）
- 执行命令：
  - `python3 scripts/build_uefi.py`
  - `python3 tests/uefi_boot_smoke.py`
  - `python3 tests/boot_smoke.py`
  - `python3 scripts/license_audit.py`

## 4. 检查结果与边界

- **通过**：
  - `tests/uefi_boot_smoke.py`：宿主 `normalize_memory_map` 单测、OVMF 1-CPU 启动（`boot_info_valid`、GOP `800x600x32`、`vm self_check`、ATA 工作盘、`xsh> ps` / `ls`）、OVMF 4-CPU SMP 启动（ACPI MADT + `xsh>`）。
  - `tests/boot_smoke.py` 与 `scripts/license_audit.py`：见当次运行输出。
- **未运行 / 已知限制**：
  - UEFI 下 `DASH.ELF` 载荷（当工作区未先 `make dash` 时跳过）、UEFI DMAR/VT-d 校验、BIOS+UEFI 混合 ISO、真机 UEFI 硬件与完整 `make smoke` 矩阵未在本组运行。
  - AArch64 端口尚未实施（仅完成宪法 v1.8 授权与共享 UEFI/PE32+ 基础）。

## 5. 下一步

1. 若需完整替代 BIOS ISO，可补充 BIOS+UEFI 混合 El Torito ISO 与 UEFI 载荷/VT-d/持久化完整回归。
2. 正式启动 AArch64 端口 **A0**：基于 `src/boot/uefi/` 新增 `arch_aarch64.hpp`（`BOOTAA64.EFI`）及 `src/kernel/arch/aarch64/` + `src/kernel/platform/virt/`，在 `qemu-system-aarch64 -M virt` + AAVMF（`edk2-aarch64-code.fd`）上跑通 `kernel_main` 与 PL011 串口。

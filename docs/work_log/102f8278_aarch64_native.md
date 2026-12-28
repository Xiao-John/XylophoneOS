# 102f8278 AArch64 native runtime and dual boot qualification

2026-12-26 至 27 日，分支 `codex/aarch64_runtime_boot_manager`。
[移植计划](../plans/aarch64.md) · [使用说明](../boot_manager.md) ·
[客体报告与串口](../reports/aarch64_native/README.md)

## 交付与来源

| 提交 | 范围 |
|---|---|
| `84a194e1` | A0，AAVMF 进入 EL1，规范化交接和早期页权限检查 |
| `c054f011` | A1，高地址 MMU、异常探针、真实物理页与 COW 自检，第一版双目标 ESP 和 GRUB |
| `4b8e6f4d` | A2–A5，共享调度运行时、EL0 与设备、静态 SDK、独立工作盘和恢复槽 |
| `541629ee` | 绑定两种架构的 A/B 输入、EFI 与 SDK，补齐策略边界和直接 EFI 返回固件证据 |
| `e5cad8f2` | 收紧构建身份和 SDK 选项检查，用实际维护命令激活、回滚、导出，实测 GRUB 返回固件 |
| `17f6aee4` | 统一生成头文件的调试路径，新增跨输出目录的独立系统复建测试 |
| `fecad076` | PC 启动安装使用 Files 维护租约，补齐两种 EFI 载荷客体及 BIOS 完整 ELF 验收 |

`src/kernel/runtime/` 复用进程与线程生命周期、调度、IPC、VM/COW、等待和设备授权。
`src/kernel/arch/aarch64/` 负责页表、异常向量、用户返回检查、TLS 和 FP/SIMD 现场。
`src/kernel/platform/virt/` 只配置所需的 GICv2、计时与设备资源。用户态经 `svc #0`
沿用共享编号。x86-64 执行域对 ARM 返回 unsupported。细节见
[ABI 登记](../contracts/abi_registry.md#aarch64-virt-原生-profile)和
[时间域](../contracts/time_domains.md)。

EL1 完成早期诊断后把 PL011 交给启动控制台进程。用户态串口服务持有一个独占 MMIO 页，
负责 UART 数据传输。初始 Files 在受信配置中只获得 PCI 00:02.0 块设备，复用用户态
Virtio、FatFs 和已有的同步协议。禁用 DMA 和缺盘分别启动验证。授权与撤销见
[virt 契约](../contracts/aarch64_virt.md)。ELF 解释、动态任务装载和命令策略由用户态执行。

## 构建与复验

宿主为 macOS arm64、Python 3.12.15。ARM 使用 Clang/LLVM 23.1.8、LLD 23.1.1
（`rust-lld -flavor gnu`）。PC 使用 `x86_64-elf` GCC/G++ 16.2.0、Binutils
2.47.20260726 和 NASM 3.02。实际 QEMU 11.1.2 TCG，比 PC 工具锁 11.1.3 低一个补丁版。
ARM 固定 `virt-10.0`、Cortex-A57、1 vCPU、512 MiB、GICv2，PC 使用
`pc-i440fx-10.0`、`qemu64,+rdrand`、512 MiB。两种 EFI 固件来自 edk2。
GRUB 2.12-9+deb13u4 的二进制和来源见[锁文件](../../config/grub_efi.json)。
用锁定的 `grub-common` 软件包核对随盘版权文本，22,963 字节与上游完全相同，
SHA-256 为 `bd3b5f8b4b6f3592bb1b597c6fb4557516db1a3a51a8c0ade5eb1e0dd09a7e1e`。
该文件按原始字节检出，保留第 41 行末尾的空格。

```sh
D=build/arm_port/delivery
make smoke_boot_delivery BOOT_WORK="$D"
python3 scripts/boot_manager.py verify "$D/direct"
python3 scripts/boot_manager.py verify "$D/grub_efi"
python3 tests/aarch64_boot_smoke.py --build-dir "$D/rescue/aarch64"
python3 tests/aarch64_boot_smoke.py --build-dir "$D/aarch64"
python3 tests/aarch64_sdk_host.py --system "$D/aarch64"
python3 tests/aarch64_sdk_host.py --system "$D/rescue/aarch64"
python3 tests/aarch64_native_smoke.py --system "$D/aarch64" --denied "$D/rescue/aarch64" --output "$D/native"
python3 tests/f22_demand_zero_guest.py --system "$D/x86_64" --output "$D/pc_f22"
python3 tests/cpu_time_guest.py --system "$D/x86_64" --output "$D/pc_time"
for n in 1 4; do
    python3 tests/mwh_execution_domain_guest.py --system "$D/x86_64" --cpus "$n" --integration --output "$D/domain_$n"
done
for n in 1 2 4; do
    python3 tests/smp_runtime_guest.py --system "$D/x86_64" --cpus "$n"
done
python3 scripts/license_audit.py --build "$D/x86_64"
python3 tests/package_p2_persistent_gate.py --system "$D/x86_64" --output "$D/persistent_guard"
python3 tests/package_p2_maintenance.py --system "$D/x86_64" --output "$D/maintenance"
python3 tests/boot_payload_source_host.py --sanitize --out "$D/reader"
```

首次运行选用空的 `D`，重跑时选新的输出目录。构建串行进行，GRUB 使用已按锁文件核验的
本地缓存。`smoke_boot_delivery` 先执行 `smoke_boot_work`，再运行完整内核与安装测试。
`smoke_boot_work` 调用两架构的构建器、打包器、`uefi_host.py`、
`boot_manager_host.py` 和 `boot_manager_smoke.py`，从 A 槽工作构建生成基包，
逐架构执行 `update --activate` 写入真实 B 槽，并用生成的介质启动。`select` 回到 A
后整包应与初始双槽包相同，`export` 后核对逐文件字节。负例只修改临时副本。

| 目标 | A 工作槽 | B 恢复槽 |
|---|---|---|
| ARM | `05e73b1237a11415`，`--trusted-virtio` | `3dbe700b5ac02473`，禁用工作盘 DMA |
| PC | `0ecae54bd3606f7f`，常规构建 | `a3cdd633ec51da99`，`--quiet-demos-on-launch` |

本轮按提交 `fecad076526b672e23f5cb9d078060e97ee77916` 提取 Makefile、VERSION、
许可证材料、`src/`、`scripts/`、`tests/` 和 `config/`，在独立目录生成四套构建。
逐一对照 Git 对象、实际工作区文件和清单摘要，ARM 每槽 206 份输入，PC 每槽
3,198 份，合计 3,202 份不同路径。两个 ARM 槽还用相同工具、不同输出目录复建。

## 运行时结果

四套构建的来源并集摘要为
`32b97c9409e67aa86f27df657f32fe75e1c56d522c2cfcd1a8e285129c98cd96`。
[原生五次启动](../reports/aarch64_native/native.json)覆盖禁止 DMA、缺盘、
新盘初始化、执行和冷启动。未主动让出的 spinner 在两次采样间从 46 tick 推进至 49，
子进程故障后重新获得命令提示符。13 项行为均通过。两种 ARM 构建各完成
正常启动、错架构和数据损坏检查。工作槽 SDK 的 5 项检查包括独立目录逐字节复建。

[PC 组合](../reports/aarch64_native/pc_regression.json)通过 7 项 F22、2 项 CPU 时间和
1/2/4 核运行时回收。MWH 单核与四核各通过 43 项集成子集。每组 38 项为
`passed`，4 项为 `passed_first_attempt`，另有 1 项未绑定调用拒绝，原始状态均为
`passed_subset`。动态加载、微信、信号与 Linux clone/futex 按该组回执另列。

## 两次交互启动

在宿主终端将交互串口接到 QEMU，按 Xsh 提示逐条输入命令。
以下示例用新的工作盘复验。[完整串口](../reports/aarch64_native/console_serial.json)
保留启动菜单、输入、编辑器提示和存储计数。

```sh
W="$D/arm_work.img"
make disk_aarch64 AARCH64_WORK_DISK="$W"
python3 "$D/aarch64/sdk/xos_cxx.py" --verify
python3 "$D/aarch64/sdk/xos_cxx.py" tests/fixtures/aarch64/sdk_probe.cpp -o "$D/arm_work.elf"
cmp "$D/arm_work.elf" "$D/native/native.elf"
python3 scripts/work_disk.py "$W" mkdir /arm
python3 scripts/work_disk.py "$W" import /arm/native.elf "$D/arm_work.elf"
python3 scripts/boot_manager.py run "$D/grub_efi" --arch aarch64 --work-disk "$W"
```

GRUB 默认选择 A。进入 Xsh 后依次执行下列操作。编辑器把输入的文本行和换行符一起保存。

```text
demo quiet
ps
ls
exec-file hello.elf
edit /arm/note.txt
XOS ARM persistent note
:wq
cat /arm/note.txt
exec-file /arm/native.elf virt
cat /arm/proof.txt
sync
files-resources
```

第一次会话完成 189 个请求和 34 次 FLUSH。在刷盘成功、在途请求与失败数均为零后，
按 Ctrl-C 结束 QEMU。宿主导出两个文件，再以直接 EFI 启动同一工作盘。

```sh
python3 scripts/work_disk.py "$W" export /arm/proof.txt "$D/arm_proof.txt"
python3 scripts/work_disk.py "$W" export /arm/note.txt "$D/arm_note.txt"
python3 scripts/boot_manager.py run "$D/direct" --arch aarch64 --work-disk "$W"
```

第二次会话先执行 `demo quiet`、`cat /arm/proof.txt`、`cat /arm/note.txt` 和 `ls /arm`。
读到 `hello from native AArch64` 和先前保存的笔记后再运行 `exec-file /arm/native.elf virt`。
两次均输出 `ARM_SDK_PASS files=sync` 和 `ARM_SDK_FINI`。执行 `sync` 和
`files-resources` 后确认 106 个请求完成、16 次 FLUSH 成功，按 Ctrl-C 退出。
两次导出的 26 字节程序输出和 24 字节笔记均逐字节相同。

```sh
python3 scripts/work_disk.py "$W" export /arm/proof.txt "$D/arm_proof_after.txt"
python3 scripts/work_disk.py "$W" export /arm/note.txt "$D/arm_note_after.txt"
cmp "$D/arm_proof.txt" "$D/arm_proof_after.txt"
cmp "$D/arm_note.txt" "$D/arm_note_after.txt"
```

## 完整内核与安装介质

读入同批四槽构建，下面两条命令可分别复验，输出路径选空目录。

```sh
python3 tests/boot_identical_kernel_guest.py --inputs "$D" --rescue-inputs "$D/rescue" --output "$D/identical_again"
python3 tests/boot_payload_guest.py --inputs "$D" --rescue-inputs "$D/rescue" --output "$D/payload_again"
```

常规 PC ISO 携带去除调试信息的 `kernel_boot.elf`。核对常规映像和完整内核的入口、
三个 PT_LOAD 的字节、尺寸、映射、对齐和权限相同后，测试先按原参数逐字节复建
光盘加载器，再按完整 ELF 的长度重汇编。测试光盘装入与两个 EFI 包相同的
`kernel.elf`。A/B 各自用 1 核及 4 核进入 Xsh，见[四项回执](../reports/aarch64_native/identical_kernel.json)。

[载荷测试](../reports/aarch64_native/payload.json)只使用这批 PC SDK 编译的 dash
和工作槽自带的 hello。直接 EFI 与 GRUB 各在 PC 空盘安装、移除载荷后冷启动、用
ARM 读取同一张 ESP。四次 PC 会话均执行 `dash -i`、`echo`、`exit` 和 `sync`，
关机后按字节核对文件。ARM 运行自己的 `hello.elf`，离线检查没有 PC 安装目录。

其余七次 PC 启动覆盖双成员 XOSBND1 首次安装与重复执行、同长冲突、第二个成员
摘要错误、恢复标记优先、XOSBREF1 固定文件成功及来源变化拒绝。每次关机后
只读挂载工作盘核对预期文件或目录的缺失。另用[两组 P2 回归](../reports/aarch64_native/maintenance.json)
核对 9 项准入、租约与回收行为和 7 项恢复门禁行为。具体顺序见[载荷契约](../contracts/xos_bundle_v1.md)。

## PC 安装回归

[光盘和硬盘回执](../reports/aarch64_native/pc_media.json)及
[串口](../reports/aarch64_native/pc_media_serial.json)覆盖既有 PC 安装通路。
光盘夹具固定读取源码根下的 `build/`。复验时将 `S` 指向独立提取的该版源码，
将 `D` 设为上述四套构建所在目录的绝对路径。以下命令使用空的 `$S/build`。
两次光盘实测各通过 5 项，均从新安装的 dash 启动了独立 ELF。

```sh
D=$(cd "$D" && pwd)
mkdir -p "$S/build"
for f in manifest.json boot_sector_iso.bin kernel_loader_iso_file.bin kernel_boot.elf user_hello.image.elf; do
    cp "$D/x86_64/$f" "$S/build/$f"
done
(
    cd "$S"
    python3 scripts/build_dash.py --sdk "$D/x86_64/sdk" --receipt build/dash_receipt.json
    python3 scripts/build_install_iso.py --dash-manifest build/dash_receipt.json
    python3 tests/iso_dash_install.py --external --report build/raw.json
    python3 scripts/build_install_iso.py --dash-manifest build/dash_receipt.json --member 5:probe=build/user_hello.image.elf
    python3 tests/iso_dash_install.py --external --report build/bundle.json
)
python3 tests/boot_disk_host.py
python3 tests/boot_disk_guest.py --system "$D/x86_64" --payload "$D/payload/dash.elf" --output "$D/edd"
python3 tests/streamed_boot_guest.py --system "$D/x86_64" --output "$D/streamed"
```

硬盘宿主 10 项、BIOS EDD 客体 12 项和单盘流式客体 6 项通过。两种硬盘夹具
各使用 41,943,373 字节的测试载荷。前者验证 RAM 模块、权限和启动布局，后者
只交接 128 字节引用，由 Files 读取盘上文件，安装后在首次启动及冷启动执行。
改变来源后检查安装前拒绝。另用稀疏盘从 2 TiB 以上的位置读取偏移超过 4 GiB
的 ELF 头表和段，并验证段越界时在进入内核前停止。

## 既有 XPK 的本地安装

[三次启动回执](../reports/aarch64_native/xpk_compat.json)与
[安装串口](../reports/aarch64_native/xpk_compat_serial.json)记录与既有
`xos-x86_64-glibc-ghcr-smoke-v1` 二进制的兼容性。先按原构建回执核对
`xypm.elf`、按原 OCI 层摘要核对 `xypm-smoke.xpk`，逐文件校验归档清单。
以下等价命令中 `INSTALLER` 和 `XPK` 指向该回执对应的本地文件。

```sh
python3 - "$D" "$INSTALLER" "$XPK" <<'PY'
from pathlib import Path
import sys
sys.path.insert(0, 'scripts')
import xos_bundle as xb
root, installer, package = map(Path, sys.argv[1:])
blob = xb.build([(xb.TYPE_DASH, 'dash', (root / 'payload/dash.elf').read_bytes()),
                 (xb.TYPE_TOOL, 'xypm', installer.read_bytes()),
                 (xb.TYPE_AUX, 'smoke.xpk', package.read_bytes())])
assert len(xb.parse(blob)['members']) == 3
(root / 'install.bundle').write_bytes(blob)
PY
python3 scripts/boot_manager.py pack --mode grub --seconds 0 --inputs "$D" \
    --rescue-inputs "$D/rescue" --dash "$D/install.bundle" --output "$D/grub_xpk"
python3 scripts/make_work_disk.py "$D/xpk_work.img" --size-mib 512
for medium in grub_xpk grub_xpk direct; do
    python3 scripts/boot_manager.py run "$D/$medium" --arch x86_64 --work-disk "$D/xpk_work.img"
done
```

每次在 `xos64>` 输入 `run`，再执行 `demo quiet`、`maint-status`、`xypm list`、
`cat /usr/share/xos.xypm-smoke/marker.txt` 和 `sync`，刷盘成功后退出。
首次从 GRUB 安装并提交包事务，第二次识别已安装的三个成员，第三次从移除载荷的
直接 EFI 引导。每次均列出 `xos.xypm-smoke 0.0.1-r0`，读回标记，维护会话已释放。
每次关机后离线核对七个文件的完整内容，确认没有残留事务、提交标志或暂存数据。

## 兼容性检查

额外启动四次。ARM 使用[原 A0 回执](../reports/aarch64_a0/aarch64.json)所列
`d6dcdd64d9809a90` 的 `kernel.elf` 和对应构建清单。将 `A0` 指向保留的 A0
构建目录，先核对内核摘要。分别在直接 EFI 和 GRUB 下用当前加载器启动旧 B 槽。
PC 从同一批 A 槽构建的单内核 ESP 启动，挂单独的 FAT32 工作盘。等价手工命令如下。

```sh
for mode in direct grub; do
    python3 scripts/boot_manager.py pack --inputs "$D" --arch aarch64 \
        --rescue-build aarch64 "$A0" --default B --seconds 0 --mode "$mode" --output "$D/legacy_$mode"
    python3 scripts/boot_manager.py run "$D/legacy_$mode" --arch aarch64
done
python3 scripts/make_work_disk.py "$D/pc_single.img" --size-mib 512
for n in 1 4; do
    python3 scripts/run_qemu.py --uefi --image "$D/x86_64/xos-uefi-esp.img" \
        --work-disk "$D/pc_single.img" --cpus "$n"
done
```

ARM 两次均在 B 槽打印 `[boot] result=ready stage=A0`。PC 两次均验证 GOP 800×600、
ATA 和在线核数，在 `xos64>` 输入 `run`，再在 Xsh 执行 `ps`、`ls`。
复验时每次看完结果按 Ctrl-C 退出。见[兼容回执](../reports/aarch64_native/compat.json)
与[四次启动的串口](../reports/aarch64_native/compat_serial.json)。

## 发现与修正

- 早期 ARM 链接布局在 GOT、低对齐初始化 TLS 和更高对齐的零填充 TLS 组合下会产生
  错误偏移。链接脚本和 worker 分配器使用共同的最大对齐。混合模板夹具检查主线程与
  连续三次创建并回收的线程，另有跨页清零、64 位返回值、唤醒和超时检查。
- `primtest` 原本按旧任务上限预留句柄，累积失败时可能跳过清理。现在用
  `XOS_PROCESS_CAPACITY` 并逐项执行回收。F22 的预算夹具按当前映射预算验证回滚。
- Apple Silicon 宿主的部分 PC 夹具混入宿主架构语义。明确选择 x86-64 编译并处理
  固定地址映射差异，继续运行原有 CPU 时间、IPC、任务容量和内存回归。
- PC 可选 EFI 在常规系统构建完成后生成，改由 `uefi_manifest.json` 单独绑定加载器和
  内核。旧 EFI 曾缺少返回固件标志，旧 PC 输出也因 Makefile 摘要过期被拒绝。
  两个 PC 槽均重新构建。早期 16 例和单一 PC 构建的矩阵只保留阶段意义。
- 直接 EFI 的 Esc 返回 `EFI_ABORTED`，edk2 随后进入 Shell。GRUB 的 `exit` 成功退出，
  edk2 转到 `UiApp`。初次把 GRUB 也按 Shell 观察导致等待超时。查看串口后按实际
  界面分开验证，GRUB 要求选中返回项并出现 `Boot Maintenance Manager`。
- 宿主对未知 ARM 阶段、PC 构建 ID 与来源摘要不一致、SDK 目标或静态链接选项变化均
  拒绝。A0 加载器只支持单内核入口，作为主加载器打包时拒绝。
- 在 `e5cad8f2` 的另一输出目录运行 `make run_aarch64_work` 时，三个 PT_LOAD 段
  的字节相同，完整内核与 ESP 的摘要却变化。DWARF 保存了生成头的随机目录。
  新测试在修正前检出内核、ESP 和清单三处差异。将该路径映射为 `./generated` 后，
  保留调试信息并逐文件复核，工作槽在独立源码目录下也生成了完全一致的产物。
- `17f6aee4` 的 PC 直接 EFI 已交付全部 297608 字节，空盘安装仍出现
  [`bundle-stage error=-1`](../reports/aarch64_native/pc_install_before_fix.json)。
  旧 supervisor 以普通会话创建受保护目录并忽略了创建失败。改用内置 worker 先获得
  Files 写租约，再固定来源和创建目录。supervisor 只按范围提供载荷并核验结果，
  待 Files 完成同步后解除准入屏障。普通 Xsh 对 `/usr/bin` 的写请求仍返回 `-16`，
  手工 `exec boot_install` 以状态 1 退出。协议只使用现有管道和进程接口。
- 试构建中的 xypm B2 冻结 profile 拒绝了新 PC SDK，报告
  `SDK snapshot not registered for profile`。本地安装回归采用已有匹配的 glibc 版
  xypm 与 XPK。使用新 SDK 编译 xypm、联网获取包及新发布资格须按相应 profile 单独验收。

## 宿主检查入口

下列命令给出运行时批次的 20 个测试入口。需要输出位置的脚本分别使用独立目录。
另有 5 个定向检查，详见[宿主回执](../reports/aarch64_native/host.json)。

```sh
H="$D/host"
mkdir -p "$H"
for name in pci_observer_host x86_64_user_return_test kernel_exit_cleanup_gate_test \
    ipc_v1_query_compat_test f22_threaded_pager_host f23_pipe_objects_host \
    f20_pager_pressure_host pio_revocation_order_host pc_speaker_lease_check kernel_copyout_host_test; do
    python3 "tests/$name.py"
done
for name in mwh_context_frames_host ipc_v1_delegation_host_test ipc_v1_grant_lifecycle_host_test; do
    python3 "tests/$name.py" --sanitize
done
for name in kernel_process_wait_race_test ipc_v1_grant_reference_host task_capacity_host observation_native_host; do
    python3 "tests/$name.py" --output "$H/$name"
done
python3 tests/ipc_peer_budget_host.py --sanitize --output "$H/ipc_peer_budget_host"
python3 tests/foundation_vma_host.py --out "$H/foundation_vma_host"
CXX=x86_64-elf-g++ python3 tests/kernel_runtime_compile.py --output-dir "$H/kernel_runtime_compile"
python3 tests/foundation_vma_capacity_host.py --output "$D/vma_capacity"
python3 tests/task_capacity_host.py --sanitize --output "$D/task_capacity_sanitized"
python3 tests/process_wait_acceptance_host.py --output "$D/wait_host"
python3 tests/cpu_time_host_test.py
python3 tests/posix_clock_host.py
clang++ -std=c++20 -O2 -ffunction-sections -fdata-sections \
    -Wl,-dead_strip,-U,_xos_console_read_hook,-U,_xos_console_write_hook \
    -Isrc/shared/include -Isrc/user/include tests/file_ui_terminal_host_test.cpp \
    src/user/sdk/text.cpp -o "$D/editor_host"
"$D/editor_host"
```

## 仓库复核

文档链接、80 项 syscall 登记、ABI 契约、仓库许可与 PC 构建许可检查均通过。
构建许可登记仍列出既有的 `vim_runtime_ncurses_release_review`。公开路径扫描覆盖
本分支全部 227 个差异文件，唯一待人工复核的路径出自 `tests/dash_c3_exec_smoke.py` 第 190 行。
它是通过 `transfer(disk, 'mkdir', ...)` 在客体 FAT32 上创建的临时目录。

本轮报告单独运行 `check_reports` 通过，根清单覆盖 27 个文件。全仓
`tests/report_manifest_check.py` 仍列出 12 个历史目录的 19 项失败，分属
glibc v2、Mobius 和 P1-D。逐项对照前次记录，并核对这些目录与基线
`4280ecda32ea521d6e51017f622555cc2f1cb4cf` 的 Git 内容一致。

## 验收边界

ARM 原生程序由宿主 Clang 配合可搬移静态 SDK 交叉编译。物理机、ARM SMP、完整
GNU/POSIX 环境、动态装载、编译器自举和 Secure Boot 均在本计划之外。
工作盘模式依赖受信 QEMU 设备和 Files 服务，未提供 IOMMU 隔离。刷盘证据覆盖正常
同步与冷启动。自动槽回退只覆盖固件移交以前的失败。后续复验可直接执行上面的命令，
或按[独立程序示例](../e04_loader_sdk.md#在-aarch64-工作盘上运行独立程序)手动操作。

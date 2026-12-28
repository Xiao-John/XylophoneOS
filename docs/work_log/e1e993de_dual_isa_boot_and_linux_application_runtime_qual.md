<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# e1e993de · 双架构引导与 MWH 组合验证

2026-12-28。验证桌面侧进程、图形和内核修改能否与双架构引导、安装器及
#700 的 AArch64 代码同时工作。[结果与原始串口](../reports/dual_isa_runtime_1228/README.md)。

## 两份冻结输入

[重建脚本](../../tests/mobius_desktop_snapshot.py)使用临时索引。以 `f3705e13`
为桌面侧基点，取 `78029c6a` 的 17 份 MWH 产品文件，得到
`b65e2741604b1e5524b3f6aacce38eb24f6bba57`。与 #700 的 `4307d37e` 在隔离对象库中
求合并树。保留两侧 ABI 和许可证记录，x86-64 取架构抽象后的第二参数及
返回值字段。[冲突解析](../../tests/f31_snapshot_host.py)核对冲突集合及最终树号。
本地分支保持各自历史。

| 阶段 | 树 | 系统 | 已逐项核对的源码 / 产物 |
| --- | --- | --- | --- |
| combined_boot | `f640688542fa99cfcc62bee8374cb33ab8d2a7ff` | ARM A `a17a12f0812f395c`、B `8a0ae255928970b9` | 每份 210 / 15 |
| combined_boot | 同上 | PC A `56bde40f09759fe9`、B `2f56006940070e06` | 每份 3,395 / 365 |
| combined_mwh | `89fe745eb608dfd3c6e0b64003b5dc35bf109ad7` | PC `06bcbfb11cd9f67d` | 3,400 / 365 |

第二个阶段另取 17 份执行域、Linux 进程与 X11 夹具和验证程序。系统清单包含
测试输入，所以重新构建。执行域测试的运行目录位于桌面 Git 工作树内，外层 Git
提交号只说明运行位置，源码身份由复建树号与清单逐文件核对。
使用 x86_64-elf GCC 16.2.0、GNU ld 2.47.20260726、NASM 3.02、
Clang 23.1.8 和本机 QEMU 11.1.2。正式 CI 的 QEMU 版本另行验收。

## 命令

从收录本记录的仓库根开始，`BOOT`、`APPS` 和 `QA` 指向三个新的绝对路径。
两条父历史均须可用。Clang 指向安装的 LLVM。引导构建复用两份摘要锁定的
Debian GRUB 输入。实际先执行 `make boot_grub_work BOOT_WORK=build/combined`，
再按 `make -n smoke_boot_delivery` 依次运行最后五条检查。下面的目标包含这两步。

```sh
export PYTHONDONTWRITEBYTECODE=1 XOS_QMP_TRANSPORT=pipe
python3 -B tests/mobius_desktop_snapshot.py --stage combined_boot --output "$BOOT"
python3 -B tests/mobius_desktop_snapshot.py --stage combined_mwh --output "$APPS"
mkdir -p "$QA"
(
  cd "$BOOT" || exit 1
  make smoke_boot_delivery BOOT_WORK=build/combined
  for dir in build/combined/aarch64 build/combined/rescue/aarch64; do
    python3 -B tests/aarch64_boot_smoke.py --build-dir "$dir"
    python3 -B tests/aarch64_sdk_host.py --system "$dir"
  done
  python3 -B tests/aarch64_native_smoke.py --system build/combined/aarch64 \
    --denied build/combined/rescue/aarch64 --output "$QA/arm_native"
)
```

`UBUNTU`、`HEADERS`、`XCB`、`KERNEL`、`BUSYBOX` 和 `PACKAGES` 取已校验的
[进程输入](18682eff_mwh_linux_glibc_posix_spawn.md)和
[Ubuntu 双窗输入](51db0e8f_mwh_x11_two_top_level_windows.md)，均为绝对路径。
`PIL_PYTHON` 指向带 Pillow 的 Python 解释器。

```sh
cd "$APPS" || exit 1
python3 -B scripts/build.py --quiet-demos-on-launch
python3 -B scripts/license_audit.py --build build
for n in 1 4; do
  "$PIL_PYTHON" -B tests/mwh_x11_pair.py --system build --cpus "$n" \
    --inputs "$UBUNTU" --thread-inputs "$HEADERS" --x11-inputs "$XCB" \
    --kernel "$KERNEL" --busybox "$BUSYBOX" --packages "$PACKAGES" --output "$QA/pair_$n"
  python3 -B tests/mwh_linux_process_guest.py --system build --cpus "$n" \
    --inputs "$UBUNTU" --thread-inputs "$HEADERS" --output "$QA/process_$n"
  python3 -B tests/mwh_process_linux_control.py --guest "$QA/process_$n" \
    --inputs "$UBUNTU" --kernel "$KERNEL" --busybox "$BUSYBOX" --output "$QA/ubuntu_$n"
  python3 -B tests/mwh_execution_domain_guest.py --system build --cpus "$n" \
    --integration --output "$QA/domain_$n"
done
```

组合实测通过。UEFI ELF 准入每架构 21 项，管理器宿主 8 项。单核和四核
原生执行域的 83 次更新在各自首轮全部成功。分支独立测试曾有一次超时后成功
恢复，见[原始对照](../reports/mwh_linux_spawn_1228/README.md)。应用系统
许可检查覆盖 22 份材料，登记保留 `vim_runtime_ncurses_release_review`。

[离线重放器](../../tests/dual_isa_runtime_evidence.py)从公开目录逐段读回原始串口。
后续若任一父分支变化，重新冻结并复跑对应矩阵。XEW 原生文件用例见
[Apple VZ 记录](653a5183_apple_vz_native_files_cold_reads_through_xew.md)。
ARM 单核原生能力、PC 的 MWH 和 Qt 产品各用自己的输入，不能互相代替。

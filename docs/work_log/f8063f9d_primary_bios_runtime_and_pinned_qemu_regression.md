<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# f8063f9d · PC BIOS 默认构建与锁定版 QEMU 回归

2026-12-28。接续[双架构预合流](e1e993de_dual_isa_boot_and_linux_application_runtime_qual.md)，
本次单独验证桌面分支的默认构建。[回执与串口](../reports/x86_runtime_1228/README.md)。

## 基线及修复

1. `51604926` 产生 `24901ed78ec0fee1`。本机 QEMU 11.1.2 与工具锁不符。
   Demo 收到新版启动记录后退出 91。`dda8db4c` 采用 `4b8e6f4d` 的 v1 至 v3
   共同前缀检查。在 11.1.3 下，`7f75cb4580ef641d` 的 Demo 恢复退出 42。
2. 原语测试假设进程上限为 8，当前配置已是 64。失败后短路表达式还会跳过子进程回收。
   `aa26acf2` 同步 `4b8e6f4d` 的配置容量检查并确保每次执行回收。
3. 内核末尾已经越过 4 MiB。原测试从固定地址读取两张叶表，遗漏末段权限。
   `ddcbfa8c` 依据引导布局和实际 PML4、PDPT、PDE 检查三张叶表及整个内核的权限。
   `adb055ee1fcc7f22` 的进程与 E08 工作盘组通过。宿主描述符测试仍要求
   Linux 专用的低地址固定映射，macOS 无法提供。
4. `0cb760a5` 改为对受测的物理区间做宿主地址转换，保留实际边界验证。
   普通、ASan 和 UBSan 宿主测试通过。`86863448` 另增三组叶表定位和权限测试。

## 环境及复建

使用 x86_64-elf GCC 16.2.0、GNU ld 2.47.20260726、NASM 3.02、
Apple Clang 21.0.0、LLDB 2103.0.37.1。QEMU 11.1.3 来自 Homebrew 公式
`6c78d18a28a5ad3ce07287be27541daf0ed5d318` 的 `arm64_golden_gate` 包，
包摘要 `633b1cb3f1fac3e73e0dc7b686284c634a8344c1235f04e0d84d9c5727e221a0`。
本地提取 x86 模拟器与固件，解析本机库路径并重新签名，最终可执行文件摘要见回执。
`SRC`、`QA` 为全新的绝对路径，`QEMU_BIN` 为锁定版模拟器所在目录。

```sh
mkdir -p "$SRC" "$QA"
git archive 0cb760a5aaa846cd9f09c51b945d12cb75911bfe \
  Makefile VERSION LICENSE NOTICE src scripts tests config licenses docs | tar -x -C "$SRC"
cd "$SRC" || exit 1
export PATH="$QEMU_BIN:$PATH" QEMU="$QEMU_BIN/qemu-system-x86_64"
export PYTHONDONTWRITEBYTECODE=1 XOS_QMP_TRANSPORT=pipe
make smoke
python3 -B scripts/build_mobius_multiwindow_probe.py --sdk build/sdk --output build/check_qpa
python3 -B tests/mobius_multiwindow_guest.py --system build --fixture build/check_qpa --output "$QA/placement"
python3 -B tests/smp_dispatch_stack_guest.py --system build --cpus 4 --output "$QA/stacks"
python3 -B tests/mwh_execution_domain_guest.py --system build --cpus 4 --integration \
  --strict-page-updates --case live_vm --case live_vm_read_fault --case live_vm_none_fault \
  --case live_vm_unmap_fault --output "$QA/strict_4"
```

在上述 `SRC` 复用 [Linux 输入与运行命令](e1e993de_dual_isa_boot_and_linux_application_runtime_qual.md#命令)
的 `for n in 1 4` 循环。保留 `make smoke` 的原始系统和 SDK。两档均把 `PATH` 和
`QEMU` 指向同一锁定版，用同一份 Linux 进程探针和相同的 XCB 客户端及依赖。
许可检查通过 21 份材料，保留 `vim_runtime_ncurses_release_review` 待核。

## 严格模式记录

首次执行完整四核 `--integration --strict-page-updates` 时，第 12 步解除映射遇到
`tlb_wait_failed`，用时 10,008,500 ns，上限 10,000,000 ns。操作返回 −7，
旧内容仍可用，重试成功，资源回到 `[129355, 3, 1]`。严格检查在本用例判为失败。
该次显式指定 11.1.3，环境中按名称取得的版本字段为 11.1.2，保留在独立失败记录。
统一工具路径后，四个严格用例分别首次成功 42、12、13、16 次。这是同一映像与
`live_vm.elf` 上的复测，负载下等待超限仍须跟踪。完整 68 项使用常规判据。

在收录证据的仓库根执行 `python3 -B tests/x86_runtime_evidence.py` 和
`python3 -B tests/dual_isa_runtime_evidence.py`，分别读取两个独立系统的原始串口。
四核首条执行域命令的提示符与回显之间出现 PID 9 从 CPU 2 迁往 CPU 1 的调度记录。
重放按完整的迁移行识别这一边界，保留原始字节，仍逐档要求 68 条命令及对应结果。

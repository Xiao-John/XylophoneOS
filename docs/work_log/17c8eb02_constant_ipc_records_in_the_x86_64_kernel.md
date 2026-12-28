<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# 17c8eb02 · x86-64 内核的 IPC 静态初始化

2026-12-28。对照两架构内核时发现，旧 x86-64 构建的 `kernel.elf` 有 8 字节
`.ctors` 和一个 `_GLOBAL__sub_I_` 构造函数。反汇编显示它写入 IPC 记录。
启动只清零 BSS。已有 `.init_array` 检查遗漏了交叉工具链生成的旧式段。
未据此认定某次运行故障由它引起。

沿用第二架构运行时已经验证的做法，端点、挂起调用和授权映射三个表改用
`constinit` 加显式值初始化。链接器保留构造、析构和初始化数组输入段做长度检查。
存在任何回调即失败。`tests/kernel_initialization_host.py` 用真实汇编器、链接器
和内核脚本，在默认和 `--gc-sections` 两种模式下各验证 1 个干净链接与 10 种
回调段拒绝。`tests/kernel_smoke.py` 对最终产物的检查同时覆盖这几种段名。

## 实测

从 `0d5bda9dee7485e30cc282167aa8e93fa334cd3b` 叠加本次提交的
`src/kernel/arch/x86_64/tasks.cpp`、`kernel.ld`、`tests/kernel_smoke.py`、
`tests/kernel_initialization_host.py` 和 `docs/cpp_subset.md`。
完整树 `030504737c189c7a3249b7cfcfa191a908ed1ab1`，系统 `235687b124da6a94`，
3,284 个源输入、362 个产物。用 `scripts/build.py --quiet-demos-on-launch` 构建，
`x86_64-elf-readelf -SW` 与 `x86_64-elf-nm -C` 核对无回调段与静态构造入口。
以下两组用 QEMU 11.1.2 运行，另有版本锁的总烟测单独验收。

```sh
python3 -B tests/kernel_initialization_host.py
python3 -B tests/f20_ipc_resource_guest.py --system build --output "$OUT/pools"
python3 -B tests/f23_ipc_pager_capacity_guest.py --system build --output "$OUT/pager"
```

F20 将 32 个端点全部用完，下一次申请被拒绝，退出后六个池占用全为零。
资源回到 129,356 空闲页、3 任务与 1 完成项。F23 在普通调用饱和期间实测分页
异常仍可向前推进，回收后为 129,432 空闲页、2 任务、0 完成项。Files 及 IPC
细项均与各自初值相同。两个测试绑定同一 ISO
`ff777f6693bcf542d0a36cfe5df4179a4d66b468b6c78bde4b82a9c93eaecf65`。

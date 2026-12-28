<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XEW 命令与终端延迟

2026-12-28，Apple Silicon，macOS 27.3（26C62），Apple Virtualization.framework，
单核 512 MiB。旧版 A 为 `70945694ec042836`，新版 B 为 `63f12c39c0172ca3`。
两包使用字节相同的签名宿主、工作盘种子和原生示例。每轮使用新实例，
顺序为 A、B、B、A。每项先预热一次，冷启动每版共 10 次，其余每版各 40 次。
合并同版样本后计算中位数和最近秩 P95，单位为毫秒。负值表示耗时降低。

| 路径 | A 中位 | B 中位 | 中位变化 | A P95 | B P95 |
|---|---:|---:|---:|---:|---:|
| `cold_hello` | 614.83 | 616.86 | +0.3% | 922.84 | 732.39 |
| `status` | 24.64 | 22.81 | -7.4% | 62.70 | 71.25 |
| `ping` | 41.59 | 30.22 | -27.4% | 114.02 | 70.41 |
| `control_hello` | 39.77 | 11.64 | -70.7% | 166.48 | 48.88 |
| `cli_hello` | 87.84 | 55.59 | -36.7% | 171.43 | 138.50 |
| `cli_cat_60k` | 464.71 | 55.05 | -88.2% | 551.36 | 260.94 |
| `xsh_hello` | 216.85 | 175.29 | -19.2% | 242.48 | 231.26 |
| `xsh_sync` | 23.57 | 0.65 | -97.3% | 39.73 | 34.23 |
| `exclusive_hello` | 370.47 | 309.87 | -16.4% | 403.47 | 390.04 |
| `exclusive_sync` | 35.36 | 33.98 | -3.9% | 42.41 | 49.53 |

两个新版轮次的 60 KiB 往返中位数为 78.57 和 49.10 ms，两轮旧版为 461.00 和
465.48 ms。常驻 CLI 与控制接口也都在两轮中变快。冷启动中位数基本持平。
宿主还有其他负载，尾延迟波动明显，独占 sync 和本地 status 的 P95 上升。
常驻 sync 在新版两轮分别为 0.42 和 22.95 ms，合并中位数不能代表稳定延迟。
本次只测命令路径，计算吞吐、空闲功耗和跨平台表现另需测量。

## 测量边界

- `cold_hello` 每次启动新 VM、执行、同步和关机。首次建盘落在预热中。
- `status` 是本地 CLI 查询，`ping` 增加客体往返。`control_hello` 由 Python
  直接连接常驻进程的 Unix socket，包含本地协议、Virtio socket、客体执行和同步。
  `cli_hello` 还包括启动 CLI。两者均验证程序结果。
- `cli_cat_60k` 经标准输入发送 61440 字节并逐字节比对回传。
- `xsh_*` 与 `exclusive_*` 分别经常驻接入和独占 VZ 终端，从真实 PTY 写入
  `exec-file /xew/hello` 或 `sync` 到收到输出及下一提示符。独占终端另起 VM，
  启动时间在采样之外。终端包括输入回显、命令解析和提示符，不能当作纯进程执行耗时。

[原始纳秒样本和宿主负载](samples.json) · [回归检查摘录与设备模型回执](checks.json) ·
[实现和测试记录](../../work_log/ccabcbf0_xew_command_latency.md)

## 复现

使用两份解压后的独立包，把 A 和 B 设为各自的 `xew_guest` 目录。
在同一台 Apple Silicon Mac 上运行，脚本统一使用当前仓库的 `build/xew`。

```sh
make smoke_xew
python3 tests/xew_latency.py "$A" "$B" "$B" "$A" --count 20 --cold 5 --output build/xew_latency.json
```

单独测量当前构建可用 `python3 tests/xew_latency.py build/xew_guest --output build/xew_latency.json`。

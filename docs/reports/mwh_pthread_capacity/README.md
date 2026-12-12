# MWH F13-C9 · 真实 pthread 的线程树容量与信号重启

本地执行源 `234fee0f5b00360adec24132d62abfd4eae5323c`。CI 执行合并树
`ad1d0c113ade8f27c6ec7acc0ef545d6bb42d042`，与执行源 Git 树一致。
系统与 SDK build 均为 `01d5bc6e6a9ec819`，两端的 SDK 清单和探针 ELF 分别绑定到对应报告。
[CI 运行](https://github.com/Xiao-John/XylophoneOS/actions/runs/48948387454)的归档
`16606375186` 经 SHA-256 与 ZIP CRC 核对。原始归档 SHA-256 为
`e0aebaf701111b40fcd611899968dac9b7b6688101fd77016d80eb4fd5595b71`。

| 环境 | 动态套件 | 原生回归 | 动态基线 空闲页 / 任务 / 完成项 |
|---|---:|---:|---|
| 本地 1 CPU | [20/20](dynamic_1.json) | 未运行 | 129328 / 3 / 1 |
| 本地 4 CPU | [20/20](dynamic_4.json) | 未运行 | 129327 / 3 / 1 |
| CI 1 CPU | [20/20](ci_dynamic_1.json) | 45/45 | 129328 / 3 / 1 |
| CI 4 CPU | [20/20](ci_dynamic_4.json) | 38/38 | 129327 / 3 / 1 |

本档测量默认 `exec-driver` 路径。执行域声明的上限为 128 个上下文。
[进程树累计预算](../../contracts/process_tree_budget.md)同时覆盖 launcher、broker
和目标。四份动态报告中的 sys87 快照均为 3 个进程、128 个已用线程、128 个名额。
此时 Linux 侧恰有 126 个线程，含主线程和 125 个工作线程。每个工作线程配置
64 KiB 栈和 4 KiB 保护区。配置请求来自 glibc pthread 属性。

| 现场 | 验证值 |
|---|---|
| 两个 PRIVATE 地址真正挂起 | 63 和 62。每个工作线程都有不同的虚拟 TID 和 TLS 地址 |
| 下一次 pthread_create | EAGAIN (11)，clone 返回 -11，虚拟 TID 未递增 |
| SIGUSR1 与 SA_RESTART | TID 2、65、126 各一次，处理函数在预期 TLS 上运行 |
| 三次 rt_sigreturn | 每次后重新进入各自原队列，顺序为第一、第二、第一 |
| 一次 FUTEX_WAKE_OP_PRIVATE | 领取 125 人，逐一 join，125 个不同的 clear_child_tid 地址 |
| join 后重建 | 下一个虚拟 TID 为 127，新线程正常退出 |
| 资源 | 每例恢复本轮空闲页、任务和完成项，最后再运行 true |

[本地 Linux](local_capacity_linux.serial.txt)及 [CI Linux](ci_capacity_linux.txt)
分别使用对应 XOS 单核探针的相同 ELF、锁定 loader 与 libc。两次对照都能再
创建一个线程。四份正式报告各有一次工作线程退出唤醒阻塞 join，预跑中曾观察到两次。
[单核实测](dynamic_1.serial.txt) · [四核实测](dynamic_4.serial.txt) ·
[CI 单核](ci_dynamic_1.serial.txt) · [CI 四核](ci_dynamic_4.serial.txt)

## 保留的预跑失败

最初按执行域上限计划创建 127 个工作线程。使用 C8 执行源 `39f48ed9`
构建的系统及 MWH，在单核第 126 次创建处返回 EAGAIN，应用以 2 退出。
[预跑源码](preflight_127_source.c.txt)和[原始串口](preflight_127_failed.serial.txt)
记录 125 次成功创建、125 次实际入队和三项进程回收。预跑缺少独立的末尾资源快照，
未计入正式通过数。正式探针保留同一拒绝点并要求后续重启与回收成功。

| 预跑输入 | SHA-256 |
|---|---|
| 自有探针 ELF | `b53abf99374fddebbddb248822a5d0a78cf938f9191fff7710bd28d64ae87615` |
| MWH | `9f88a18b9d79939211e3ca0d2e23b719d97ececa3a8e47303f9acf37bde67042` |
| 系统 ISO | `dda8784e19436654487ba3317f9ea77f18ea7b7282eae25cd1cde454058d51b3` |

在仓库根目录运行 `python3 docs/reports/mwh_pthread_capacity/replay.py`，
[复核脚本](replay.py)重新读取原始串口，将解析结果逐字段与 JSON 对照。
每轮另外变更配额、拒绝值、被中断线程、重启线程、唤醒人数、清零记录、复用
TID、重新入队八项中的单项，要求拒绝。变更仅在内存进行。见[回放](replay.txt)。

四核测试沿用同一地址空间单 CPU 调度。此处只覆盖默认树预算和上述线程
形态。[F10](../../plans/mwh_initial_design.md) 的启动采样包含辅助进程，
峰值达 131 线程。128 个目标线程、微信实际负载及同进程并行待独立验证。
[全库许可检查](license.txt)仍停在基线文件缺少 SPDX。

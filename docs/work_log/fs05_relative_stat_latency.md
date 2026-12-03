# FS-05 · 相对 stat 的目录深度耗时

以 `b76ba3f87b022c93b2de1e88be4da539f9fbe396` 为候选，使用锁定的 XOS SDK Preview 2
构建普通 BIOS/ATA 系统 `6419a887dc8f87fa`。QEMU 11.1.3 TCG 单 vCPU
各使用一张新建的 512 MiB FAT32 工作盘启动两次。两次用的是同一探针和同一镜像。

探针在固定 cwd 中分别查询含 1 层与 12 层父目录的相对路径。两个叶子都是
1 字节的普通文件。先分别预热，再交替批次顺序。每种深度每次启动 7 批、
每批 512 次 `stat()`，逐次检查返回的 inode、类型和大小。批次通过客体
`CLOCK_MONOTONIC` 计时，目录创建和同步在计时之外。两次运行后空闲页、
任务与完成记录均恢复为 129548、2、0。

| 启动 | 1 层中位数 | 12 层中位数 |
| --- | ---: | ---: |
| 1 | 1.15 ms | 15.53 ms |
| 2 | 1.13 ms | 15.25 ms |
| 合并样本 | 1.15 ms | 15.41 ms |

合并后每种深度为 14 批，共 7168 次有计时的调用。中位数按批次折算到
每次调用。测量范围是当前 FAT32 热路径的端到端时延。旧实现、冷缓存及
替代缓存策略的收益仍待独立测量。

```sh
python3 scripts/build.py --output-dir build/system --quiet-demos-on-launch
python3 tests/fs05_relative_stat_guest.py --system build/system --output build/fs05_relative_stat
python3 tests/fs05_relative_stat_guest.py --system build/system --output build/fs05_relative_stat_repeat
```

[汇总](../reports/fs05_relative_stat_latency_20261203/summary.json)保留精确中位数。
两份运行报告和串口原始记录由[证据清单](../reports/fs05_relative_stat_latency_20261203/manifest.json)校验。

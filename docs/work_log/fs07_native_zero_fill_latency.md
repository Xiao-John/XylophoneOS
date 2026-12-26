# FS-07 · FAT32 客体写零耗时

使用锁定的 XOS SDK Preview 2，在 QEMU 11.1.3 TCG 的单 CPU、512 MiB
普通 BIOS/ATA 客体上对照测试。每次启动都创建全新的 512 MiB FAT32 工作盘。
候选源码是 `0e72edc0897c042cea74dd1e96e6f70d36fbf460`。对照只反转 #535 的生产清零缓冲
改动，恢复 512 字节缓冲。两份系统的源码清单只有 Files 实现这一个文件不同，
探针 ELF 和 QEMU 的摘要一致。对照和候选的构建 ID 分别是
`61c7a0436ea18ed2` 与 `8b42be672f7c5e27`。

启动顺序为对照、候选、候选、对照。每次交替跑七次 `ftruncate` 和七次
越界定位写，每次填充 4 MiB 加 17 字节。用客体 `CLOCK_MONOTONIC` 测
调用返回时间，计时结束后再逐字节核对原始前缀、零区、写入字节、长度、偏移
及 EOF。四次启动均通过；每次启动内部的空闲页、任务和完成记录恢复基线。

| 场景 | 对照中位数 | 候选中位数 | 降幅 |
| --- | ---: | ---: | ---: |
| `ftruncate` | 605 ms | 490 ms | 19.0% |
| 越界定位写 | 620 ms | 485 ms | 21.8% |

每个镜像、每种操作的中位数汇总 14 次采样。计时覆盖普通 ATA 客体上的
文件扩展调用；逐字节读回、最终同步以及实机延迟不在计时内。

```sh
python3 scripts/build.py --output-dir build/system --quiet-demos-on-launch
python3 tests/fs07_zero_fill_guest.py --system build/system --output build/zero_fill_1
```

[配对结果](../reports/fs07_native_zero_fill_20261203/summary.json)记录控制组的
派生方式、来源和中位数。[证据清单](../reports/fs07_native_zero_fill_20261203/manifest.json)
覆盖四次独立报告、串口记录和控制组补丁。

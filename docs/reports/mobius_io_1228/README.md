<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# Files 和 Virtio 读盘复测

2026-12-28。单核 QEMU 11.1.2，TCG。见[实现与复建](../../work_log/a4fb45e7_files_sequential_cursor_and_virtio_completion_po.md)。

五档使用完全相同的 reader.elf 和工作盘。固定文件 2,097,155 字节，
按 Files 回复上限连续 read_at 并逐字节验证。首读和重开取客体单调时钟秒数，
重开前先运行两个并发读者并终止后台读者。每档均恢复原资源和 Files 池计数。

| 系统 | 修改 | 首读 | 重开 |
|---|---|---:|---:|
| ATA f99e426bba660ee4 | 基线 | 1.05 | 1.09 |
| ATA fef2d4e0b1dc7680 | 两项 | 1.05 | 1.07 |
| Virtio 98c44bb9c6252647 | 基线 | 13.27 | 11.90 |
| Virtio 383e030abc0560f8 | 仅驱动短轮询 | 0.68 | 0.77 |
| Virtio 0f2fca4ab50e0f52 | 两项 | 1.05 | 0.90 |

三档 Virtio 首次执行命令前后，完成计数均增加 1,507，含程序装载。提交与完成一致，
队列空闲且无失败。仅改驱动即可明显减少等待。ATA 首读未见可测收益。
各档一次，期间其他编译和客体负载有变化，不能据此推算单独跳过定位的收益或成本。

## 同一精简版桌面

旧 Virtio 重跑时控制器已启动，虚拟机运行超过 120 秒仍未收到桌面启动消息，
主动中止并保留 `interrupted.serial.log.gz`。新系统使用同一安装盘及原控制器。
以下为命令或选择到扫描输出的宿主秒数，均通过 Notes 输入、Demo 存活及资源回收。
Virtio 期间并行执行其他客体，ATA 期间负载较低，跨后端数字只作运行记录。

| 后端 | 桌面 | Demo | Notes | 重开 |
|---|---:|---:|---:|---:|
| ATA | 13.704 | 17.365 | 22.688 | 22.715 |
| Virtio | 19.331 | 22.151 | 27.617 | 23.037 |

```sh
python3 -B tests/files_read_sweep_replay.py
r=docs/reports/mobius_io_1228
python3 -B tests/mobius_mu7_compare.py "$r/ata.json" "$r/virtio.json" --storage
```

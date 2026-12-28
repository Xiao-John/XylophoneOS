<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# 常驻 Release 首屏实测

同一台宿主、QEMU 11.1.2 TCG 单核、512 MiB、同一 `f99e426bba660ee4` ISO 和 ATA。
每次从对应产品的全新已安装盘副本启动，检查 157 个文件、三个包、四份程序和控制器摘要。
桌面从发出会话命令起算，应用从开始点击 Dock 起算，均以 QEMU 扫描输出满足画面判据为止。
计时不包含固件、引导、登录和图形服务启动。

| 操作 | 第一组基线 → 精简（秒） | 第二组基线 → 精简（秒） | 第二组耗时降幅 |
|---|---:|---:|---:|
| 桌面 | 23.341 → 13.324 | 17.804 → 13.139 | 26.20% |
| Qt Demo 双窗 | 23.118 → 17.193 | 22.382 → 16.603 | 25.82% |
| Notes 首开 | 30.065 → 22.365 | 28.795 → 21.389 | 25.72% |
| Notes 重开 | 30.157 → 22.612 | 29.353 → 21.847 | 25.57% |

第一组基线前约 18 秒与四核 MWH 测试重叠。第二组反向执行，先精简、后基线，
测量期间单独运行客体，以这组为主要参考。每档两次样本，保留全部观测。
四份 ELF 共 107,898,000 → 70,972,616 字节，减少 34.22%。
四轮均验证 Notes 两次按键、关闭后 Demo 存活、注销和图形服务停止后的资源恢复。

## 核对

[复建步骤与独立 Virtio 探索](../../work_log/2ab05405_mu7_resident_release_footprint_and_guest_timings.md)。
`inputs.json` 为构建输入比较。`before.json` 和 `after.json` 分别合并同档两次原始样本，
保留扫描输出摘要，串口独立压缩并由根清单覆盖。`virtio_interrupted.serial.log.gz`
仅记录另一次主动中止的尝试。以下命令计算两组样本中位数的相对变化。

```sh
r=docs/reports/mobius_release_1228
python3 -B tests/mobius_mu7_compare.py "$r/before.json" "$r/after.json"
python3 -B tests/mobius_mu7_compare_host.py
```

<!-- SPDX-License-Identifier: Apache-2.0 -->
# XYPm 首次公开 GHCR CI 发版

`xypm-release-r5` 由 GitHub Actions 从锁定输入重建同 profile 的 jq、Lua、lz4、zstd
及 xypm。候选固定摘要客体验收通过后，CI 在各独立 Public 仓库提升版本标签与频道。
频道提升前已构建的 ISO 在提升后通过 `xypm --install zstd` 安装 `1.5.7-r5`。
ISO 摘要前后相同，断网冷启动确认可运行，导出的数据库核对了 revision 和 XPK 摘要。

[CI 运行与原始附件](https://github.com/Xiao-John/XylophoneOS/actions/runs/46248026522) ·
[输入和结果摘要](qualification.json) · [zstd 串口摘录](zstd_guest_excerpt.txt) ·
[发版方式](../../releases/xypm_ghcr_release.md)。

本目录是发布回执和客体日志的派生摘录。另从公开 GHCR 匿名读取四个版本标签及频道，
逐字节确认两种引用的 OCI 清单与 CI 回执一致。

主线更新至 `f2e51629` 后，重新构建系统、glibc SDK 与 xypm，独立复跑
`xypm --install zstd` 和断网冷启动通过。[主线兼容性回执](current_main_replay.json)

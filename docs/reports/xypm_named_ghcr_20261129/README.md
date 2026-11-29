<!-- SPDX-License-Identifier: Apache-2.0 -->
# 独立 GHCR 仓库的按名安装验收

本地 QEMU 使用封入 GHCR 目录的系统和同 profile glibc xypm，输入
`xypm --install jq`、`xypm --install lua`、`xypm --install lz4` 和
`xypm --install zstd`。每个包均从各自的 Public 仓库匿名拉取、校验并安装。
断网冷启动后确认四个包写入同一持久工作盘，运行四个程序并导出数据库再次核对摘要。

[资格和输入绑定](qualification.json) · [安装摘录](install.txt) · [冷启动摘录](cold.txt) ·
[发版流程](../../releases/xypm_ghcr_release.md)。

摘录选自本地原始串口日志。GitHub Actions 未运行，报告只证明本地客体组合。

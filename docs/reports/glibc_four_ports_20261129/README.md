<!-- SPDX-License-Identifier: Apache-2.0 -->
# 四个 glibc XPK 的 QEMU 生命周期验收

同一个 glibc profile、系统镜像和客体 xypm，四份独立 FAT 工作盘。
每份盘经过首次安装并执行、冷启动查询并再次执行、维护卸载、再次冷启动确认缺失。
离线读盘校验安装摘要、包内文件、卸载后的数据库和文件缺失，并确认用户文件保留。
lz4 与 zstd 的压缩往返结果在宿主从客体盘导出，逐字节比较。

[汇总与输入绑定](qualification.json) · [jq](jq.txt) · [Lua](lua.txt) ·
[lz4](lz4.txt) · [zstd](zstd.txt) ·
[复跑命令与首轮失败记录](../../work_log/e0ef4a9e_glibc_four_ports.md)

文本为本地原始串口记录的逐行摘录。完整日志、数据库导出和 XPK 留在
`build/glibc_four_ports/`。验收范围为本报告绑定的 profile 与 QEMU ATA 工作盘。

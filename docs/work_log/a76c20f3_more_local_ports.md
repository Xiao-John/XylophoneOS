# a76c20f3 第三轮静态 glibc 用户态移植

2026-12-14，延续 PR #657 的 4552a917，在一棵稀疏工作树上并行适配。
本轮新增 1 个端口、1 个命令。累计 35 个包，67 个命令，XPK 合计 55,398,400 字节。
[配方和用法](../../src/ports/_local/README.md) 与[逐包测试](../reports/local_ports_20261214/README.md) 提供复现步骤。
本地保留原始输入、包和构建回执，重复构建与验收沿用 xos-x86_64-glibc-four-ports-v1 和 GCC 16.2.0。
脚本使用已有 check_port 和本地 profile 做结构核对。SDK 适用范围和支持的选项见各端口说明。

<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# b312f6fd 用户态驱动管理器设计

2026-12-27 · `codex/driver_manager_design` · 基线 `b2b578c5` · P 类提案。

交付[设计稿](../plans/driver_manager.md)与本记录。对照设备授权 v1、DMA 隔离、
网络 v1/v2、PCM、virt 启动契约及 [F29](82524c38_f29_pcm_service.md)、
[AArch64](102f8278_aarch64_native.md) 记录。检查 supervisor 的 prepare、启动发送、
控制、wait 与 xypm 路径，以及 net_service 的 raw 应答。选择 supervisor 内部模块，
直接复用其 building child 授权和控制端身份，按服务协议分别判断就绪。
本次仅设计，未分配 ABI。M0 从统一退出收集开始，覆盖显式 wait 和提前返回，
再抽取启动事务。连接期限和清理失败的可观测性需在实现时核实。

工具为 Git 2.54.0、Python 3.12.15 和 rg。执行
`python3 scripts/work_log_id.py "driver_manager 用户态驱动管理器设计"` 取得编号。
使用 Python pathlib 和 re 相对两份 Markdown 检查本地链接目标、测试脚本与源码符号，
并用 `git diff --check` 检查新增文件，均通过。无运行时代码变动，构建、宿主行为测试
与客体验收均未运行。设计中的会话和矩阵为预期行为。

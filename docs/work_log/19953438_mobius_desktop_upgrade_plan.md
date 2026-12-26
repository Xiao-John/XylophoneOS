<!-- SPDX-License-Identifier: Apache-2.0 -->
# 19953438 · Mobius desktop upgrade plan

2026-12-09。基线 `4c5ff4ee`，分支 `codex/mobius_upgrade_plan`。

## 范围与选择

新增 [Mobius 桌面升级计划](../plans/mobius_desktop_upgrade.md)，在
[统一 SDK 接收计划](../plans/mobius_unified_widgets.md)增加入口。
核对正式会话源码、QPA、多窗口与准入契约、F20/F29 和 Widgets v2 历史回执。
将常驻多应用、窗口交互、应用发现、剪贴板、文件选择/通知、设置/输入、性能与
分发拆为 MU1–MU8，列依赖、兼容、资源与故障验收。MU0 为本次文档交付；
其余阶段状态均为 planned。

当前主线已有共享上传、绘制公平性及资源观测，计划复用这些机制并验证实际
Qt 消费者。首个可玩里程碑为桌面与两个独立 Qt 应用常驻、切换和故障回收。
全局 state 按 Discipline 的快照维护规则在功能合入时由合并者更新。

## 检查与证据

工具：Git 2.54.0 (Apple Git-157)、Python 3.12.15、GitHub CLI 2.103.3。
本次只涉及 Markdown 计划与交接；构建、QEMU、性能和产品资格均未运行。
已执行：

- `python3 tests/docs_consistency.py --output-dir build/mobius_plan_docs`：通过，
  2,994 个本地链接、80 项 syscall 登记、73 项历史来源；报告位于该输出目录。
- `git diff --check`：通过。
- `python3 tests/check_public_evidence_paths.py --index --base origin/main`：
  PUBLIC_READY，三个选中文件均已扫描，findings 为空。

## 下一步

执行 MU1，先在当时主线冻结当前会话测量与端点/进程预算，完善运行时请求契约，
再实现常驻会话并用两个实际 Qt 应用验收。后续实现按单模块独立分支/PR 推进。

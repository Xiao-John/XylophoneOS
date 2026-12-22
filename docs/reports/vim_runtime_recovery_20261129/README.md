<!-- SPDX-License-Identifier: Apache-2.0 -->
# Vim 全量 runtime 与恢复客体验证

2026-11-29，范围为 `passed_subset`。系统沿用[前次固定源码快照及系统构建](../vim_extended_final_20261129/qualification.json)，新 Vim 从锁定 codeload 归档、同一 glibc SDK/profile 和 ncurses 重新构建。构建脚本、补丁、候选 ELF、系统镜像、terminfo、runtime 文件树及测试结果的摘要见 [qualification.json](qualification.json)。本轮没有将尚未提交的代码称为已提交的最终版本。

- 完整 runtime 的 2,438 个文件安装到 `/usr/local/share/vim/vim91`，每个文件均从 FAT 磁盘导出并与构建产物 SHA-256 比对。客体自行定位 runtime，成功打开帮助并加载 Python 语法。
- 以 `undofile` 和 `/undo` 修改并保存原文件，重启客体后 Vim 报告读取 `/undo/%sample`，撤销后得到 `original`，并将结果写盘回读。
- 在交互界面将 `original` 改为 `recovered original`，执行 `:preserve`，在 Vim 仍运行时终止 QEMU。离线确认原文件未保存，交换文件 `/swap/crash.swp` 存在且为 12,288 字节。重启后 Vim 从该文件恢复内容、保存，第三次启动的客体及离线读取均确认保存结果。
- 修复交换页短读取后，交互编辑基线和扩展客体测试使用同一新 ELF 重跑通过。

首次恢复报告 E295/E309。文件服务单次读取最多返回 3,798 字节，而 Vim 的交换页读取原先要求单次返回完整页。补丁在交换页读取中循环处理短读取；零长度和错误仍报告失败。

这是显式 `:preserve` 后进程中断的验证，不证明物理断电、扇区撕裂、并发编辑、所有 runtime 功能或完整 Vim 特性矩阵。本次记录所用的旧 XPK 路径规则不接受上游两个含括号文件名，故当时通过离线工作盘工具接入。后续 XPK 接入情况见新的验收记录。测试运行日志位于本地 `build/vim_runtime_final`；复跑及配置见 [Vim 说明](../../../src/ports/vim/README.md)。

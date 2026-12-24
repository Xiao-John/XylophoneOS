<!-- SPDX-License-Identifier: Apache-2.0 -->
# Vim runtime XPK 客体验证

2026-11-29，结果为 `passed_subset`。Vim huge 候选使用 `/usr` 前缀，全量 runtime 安装位置为 `/usr/share/vim/vim91`。数据包 `xos.vim-runtime` 9.1.0000-r0 含 2,438 个上游 runtime 文件、上游许可证和构建回执，共 2,440 个文件；包大小 33,607,680 字节，SHA-256 为 `59fde8da4ac2523f778a14128913002e7287c82f4e9c14dbc1460e4906300289`。独立重复打包的摘要一致。

用绑定相同 glibc profile 的新构建 xypm 和包含更新后启动恢复器的系统镜像，在 QEMU 客体中执行带完整包摘要的 `maint-run ... install`；事务提交并完成清理。Vim 使用安装后的 runtime 加载 Python 语法、打开 undo 帮助，并确认两个含括号的上游语言文件可读。关闭客体后检查数据库的包身份及摘要，逐一导出并校验 2,440 个文件；再次启动后，原生 xypm 读回包信息，Vim 再次加载 runtime。

主机和客体的 XPK 校验均接受路径分量内的 `(`、`)`，原先的路径穿越、FAT 显式短名和大小写冲突限制仍生效。目录所有权校验与启动恢复器采用相同扩展。旧恢复器的 ABI 1 不表示支持括号：维护会话增加 `XYP_RECOVERY_PARENS=1` 能力声明，安装、升级及卸载涉及括号时，缺少该声明会在事务准备前拒绝。独立客体测试验证旧系统拒绝含括号安装及卸载、继续接受普通包，新系统完成含括号目录与文件的安装、重启读库和卸载。合成未提交日志的启动恢复测试覆盖带括号目录和文件的回滚，以及既有的提交、损坏与冲突案例。

新路径配置下，持久撤销、显式 `:preserve` 后终止 QEMU 并恢复交换文件的既有客体用例也重新通过。这不证明物理断电、扇区撕裂、所有运行时功能或完整 Vim 特性矩阵。包是数据包，Vim ELF、终端和 terminfo 需另行安装；本轮没有执行网络分发。完整日志留在本地 `build/vim_xpk_*`，复跑入口见 [Vim 说明](../../../src/ports/vim/README.md)。

[qualification.json](qualification.json) 记录源码、系统、SDK/profile、安装器和各测试摘要。系统构建清单的 2,494 项中，构建后有三个主机脚本发生变化：`tests/package_p0_cases.py` 增加大小写冲突断言，`install_runtime.py` 增加路径回执检查，`package_runtime.py` 增加暂存树复验。重复打包使用了更新后的打包脚本并得到相同包摘要；其余系统清单输入与当前工作区一致。所有相关改动尚未提交。

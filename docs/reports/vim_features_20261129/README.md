<!-- SPDX-License-Identifier: Apache-2.0 -->
# Vim 编译特性客体清单

2026-11-29，从绑定的候选 ELF 在客体执行 `vim --version` 捕获 131 个编译特性标记，92 项开启、39 项关闭。清单和 ELF、系统、测试脚本摘要见 [features.json](features.json)。标记反映编译配置，不证明该功能在 XOS 上可用或完成验收。

关闭项包含 `job`、`channel`、`terminal`，以及 Lua、Python、Perl、Ruby、Tcl、clipboard 和 X11 等接口。它们在完整目标中须分别判断依赖和平台适用性，并对目标内项目实现和验证；不能因目前关闭而推断完整 Vim 已完成。

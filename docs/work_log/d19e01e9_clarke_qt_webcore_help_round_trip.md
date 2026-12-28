<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# d19e01e9 · ClarkE 在 XOS 内往返帮助页和本地图册

2026-12-28。使用 [fb2fcd72 的异步页面切换](43cde032_clarke_cancellable_local_navigation.md)，
复用[既有 WebCore 归档及 QPA 输入](e2f9a293_clarke_loading_close_guest.md)。
按[Qt 阅读器步骤](../../src/ports/webkit/page/README.md#qt-离线阅读器)重链，
链接和运行均以 `clarke_qpa` 快照为 `--xos-source`。系统为 `files` 快照的
`ee6a216738edaae9`。在客体命令增加 `--navigation`。

[回执](../reports/clarke_navigation_1228/report.json)记录实际 ELF、字体、HTML、系统、
运行器和 11 个通过的画面。[串口](../reports/clarke_navigation_1228/guest.serial.log.gz)
保留窗口事件与退出。书签、键盘焦点、重排与滚动验证后，用 PS/2 指针点击 Help，
检查[帮助页](../reports/clarke_navigation_1228/help.png)正文边距、白底和标题着墨。
再点击 Atlas，检查[返回的图册](../reports/clarke_navigation_1228/returned.png)
的图片、布局和脚本初态。关闭后资源恢复到 `[122589,5,3]`，停止图形服务后回到
`[129352,3,1]`。本次客体覆盖本地往返。取消与失败时保留旧页由宿主 Qt 测试覆盖。

`python3 -B -W error -m unittest discover -s tests -p 'webkit_*test.py'` 通过 118 项，
包括帮助页画面的正反例。

<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# e2f9a293 · ClarkE 阅读器加载期间关闭

2026-12-28。接续[视口线程回收](cb2a5c38_clarke.md)，用源码 b6816e23 的阅读器、
Qt Widgets 6.8.3、原有软件 WebCore 归档和 QPA 组合树重新编译链接。
[运行结果](../reports/clarke_close_1228/checks.json)记录两个独立客体使用的相同 ELF、
HTML、字体、SDK 套件和系统身份。

按[构建与客体命令](../../src/ports/webkit/page/README.md)和
[上一轮平台输入](5d30c5cc_clarke_webcore_offline_page_and_qt_viewport.md)运行。
用 tests/mobius_desktop_snapshot.py 的 files 阶段重建系统，执行
`python3 -B scripts/build.py --quiet-demos-on-launch`，得到 ee6a216738edaae9。
另导出 clarke_qpa 阶段，用作链接器及客体测试的 --xos-source。
使用两个不同的输出目录。第一轮使用 b6816e23 的普通入口，第二轮使用新增的
`--close-loading`。宿主测试 `python3 -B -W error -m unittest discover -s tests -p 'webkit_*test.py'`
通过 117 项。

第一轮在[显示本地页面](../reports/clarke_close_1228/atlas.png)后操作书签、焦点、
按键、窗口宽度及滚动，核对九个画面。第二轮等待标题栏、居中提示及页面底色
同时出现，点击右上角 Close。检查从启动至退出整段串口的 CLARKE_VIEW 标志。

[加载提示画面](../reports/clarke_close_1228/preparing.png)出现后至退出没有发布页面帧。
[普通串口](../reports/clarke_close_1228/normal.serial.log.gz)与
[提前关闭串口](../reports/clarke_close_1228/loading.serial.log.gz)均确认阅读器退出 0，
回到图形基线 [122589, 5, 3]。停止图形服务后回到 [129352, 3, 1]。
当前结果覆盖本地页面首帧前的关闭。网络请求取消和同步调用的中途抢占另验。

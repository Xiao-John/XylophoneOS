<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# Daybreak 下的中英文混排

2026-12-28。XOS x86-64、Qt Widgets 6.8.3、QEMU 11.1.2。在独立安装盘副本中预置 v2 的
Daybreak 选项，启动常驻桌面。桌面与两个独立应用通过会话外观协议取得同一配色。

在 Notes 的第一行用 Shift 输入大写字母，切到拼音选「你好世界」，再输入年份。
在路径框里切换输入模式，保存并重开 `/xos-中文-2026.txt`。在正文打出 `shijie`
时切换进程，原文保持不变。

![Quick note 已输入 Qt 6，准备鼠标选择中文](quick_candidates.png)

用鼠标在 Quick note 选择「中文」，复制整行并退出 Qt Demo。在 Notes 另起一行粘贴。
保存、重开并独立导出后核对两个混排行与换行符，共 33 个 UTF-8 字节。设置文件保持原值。

![Daybreak 的 Notes 重新打开中文文件，正文为两行混排](mixed.png)

[结果摘要](results.json)从原始回执提取输入、扫描区域、应用进程、资源回收量及原件摘要。
首次验收通过后，外观驱动调整了客体路径构造和 Pillow 像素读取方式。使用相同的系统、
应用和新工作盘副本重跑，文件字节与资源回收结果一致。两张图均直接选自第二次运行。
最新驱动摘要见结果中的 `guest.driver_sha256`，首轮概况见 `previous_run`。
复测步骤见[中文输入记录](../../work_log/a9e604ba_mobius_mu6_input.md)。
本次验证的是选定 Daybreak 后的实际输入效果。切换配色本身另有独立验收。

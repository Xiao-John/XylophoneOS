<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# 常驻桌面的应用状态通知

[构建与操作记录](../../work_log/8c01e743_mobius_mu5_session_notifications.md)。
截图来自 800×600 客体的实际屏幕，每张取自对应步骤的一次完整扫描。
[根清单](manifest.json)校验本目录中的公开文件。

## 从 xsh 进入桌面

[实测结果](run.json)记录启动请求、进程、控制器、桌面构建、安装盘、通知位置、
到期时间及注销回收。[串口节选](serial.txt)按时间顺序展示同一台虚拟机的两次会话。
从打开 Notes 到再次启动桌面共检查九个画面。点 Show 后，控制器查询原请求，
桌面激活同一编辑器。关闭 Notes 后可单独撤下通知。Demo 的运行通知到期时两窗仍在，
退出通知在最后一个窗口关闭后出现。再次进入桌面时通知区恢复为壁纸。

| 画面 | 可核对的行为 |
|---|---|
| [Notes 运行中](notes_running.png) | 通知带稳定来源 xos.notes、Show 和关闭按钮，编辑器仍有插入点 |
| [Demo 已关闭](before_logout.png) | 通知来源为 friends.qt_demo，右侧只保留关闭按钮 |

## 从 Pumpkin 登录

[实测结果](pumpkin.json)记录同一批应用在 Pumpkin 专用系统上的操作。
打开 Notes 并键入 `ab`，再从 Dock 右键菜单选 Minimize。点击 Show 后检查
原文仍在，接着直接按下 `m`。丢弃更改后保留退出通知并注销。下一次同一账户登录时，
原通知区域恢复为壁纸。首轮两次登录后的首张桌面扫描画面右缘均有滚动条，
打开 Notes 到退出应用之间的画面上已消失。

首轮三窗回归时，单字母和插入点曾提前满足编辑判据。脚本随后单独检查两个字母。
一次复验在最小化后未观察到窗口恢复，记录在 `intermediate_failure`。
后续验收增加了 Show 悬停反馈检查。用相同输入及两张新建私有盘独立执行两轮，
每轮十一帧、两次图形注销和最终再认证均通过。第二轮的逐步等待和复核结果见 `repeat`。

| 画面 | 可核对的行为 |
|---|---|
| [最小化后](pumpkin_minimized.png) | 文档窗口隐去，运行中的 xos.notes 仍有 Show 按钮 |
| [恢复后继续输入](pumpkin_continued.png) | 编辑区显示 abm，鼠标停在原 Show 按钮所在位置，通知已撤下 |
| [三窗回归中退出 Notes](pumpkin_demo_survived.png) | Demo 两扇窗口仍在，计数器保持 1，xos.notes 显示 Closed 并撤下 Show |

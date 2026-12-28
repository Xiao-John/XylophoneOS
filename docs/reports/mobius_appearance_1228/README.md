<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# 切换配色时保留三个窗口和未保存的笔记

2026-12-28。在单核、512 MiB 的 x86-64 XOS 客体中，经 Dock 打开 Notes 和
Qt Demo。先键入 `a`，再将三个应用窗口分别最小化。切换配色后从 Dock 恢复这三个窗口。
两个应用的进程号、启动代次和窗口编号都保持原值。

| 切换前的两个 Demo 窗口 | 选择 Daybreak 后恢复这两个窗口 |
| --- | --- |
| ![Midnight 下的 Counter 和 Quick note](dark_demo.png) | ![Daybreak 下的同一组窗口](light_demo.png) |

桌面初次读取的是 v1 偏好。用户选择 Daybreak 后，设置页显示保存和应用成功。
原来的 Ocean 壁纸、大图标、秒钟显示和列表视图被保留。

| 切换的即时反馈 | 恢复 Notes、追加 b 并尝试关闭 |
| --- | --- |
| ![设置页已保存 Daybreak](daybreak.png) | ![笔记为 ab，出现未保存确认](guard.png) |

丢弃本次未保存内容，退出两个应用并注销。用同一个工作盘冷启动，配色仍为
Daybreak。空白笔记直接关闭，加载配色没有把新文档标为已修改。

另用全新副本放置一个版本为 3 的配置，界面显示只读，尝试点击 Daybreak 后，
设置文件的每个字节都保持原值。

![未来版本的偏好在界面中以只读方式打开](read_only.png)

三次启动共检查 13 张扫描输出。每次注销后六项图形资源均为零，停服务后恢复到
129,427 个空闲页、2 个任务、0 个完成项。每次重新核对安装盘的 157 个文件。

[结果和输入](runs.json)记录四份构建回执、三包、控制器、窗口动作及资源。
[切换](switch.log.gz)、[冷启动](reopen.log.gz)和[只读配置](future.log.gz)
保留完整串口。PNG 均直接取自客体。[构建和复验步骤](../../work_log/35decc51_mobius_persistent_appearance_and_live_qt_session.md)。

<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# Qt 启动前已有虚拟地址占用

2026-12-28。原生程序验证共享绘图缓冲的放置规则。Qt 用重新构建的常驻桌面、
会话控制器、Notes 和双窗 Demo 验证使用相同客户端时的显示和退出。
[实现、冲突来源与复现](../../work_log/1daf8e4d_interactium_shared_buffer_placement_for_qt_and_j.md)。

| 运行 | 结果 | 原始串口 |
| --- | --- | --- |
| 原生 SDK | 22 项检查。含第 16 项成功、单地址冲突、全部地址冲突三项 | [原生](placement.log.gz) |
| Qt 从 v1 设置切换配色 | 8 帧。Notes 与两个 Demo 窗口保持，未保存的 `ab` 仍触发确认 | [切换](switch.log.gz) |
| 相同工作盘重启 | 2 帧。Daybreak 保持，新笔记可直接关闭 | [重启](reopen.log.gz) |
| 高版本设置 | 3 帧。v3 原文保留，设置只读 | [只读](future.log.gz) |

桌面三次会话均记录 `upload=shared capacity=65536`。启动前和退出图形服务后
均为 129427 空闲页、2 个任务、0 条完成记录。原生配置相应为 129432、2、0。
[结果](results.json)记录所用源树、SDK、包和工作盘、检查顺序及设置读回。
所有原始扫描帧逐项核对，切换与只读的设置摘要分别与[此前的产品验证](../mobius_appearance_1228/README.md)
一致。原生、桌面及 ClarkE 的构建各自绑定输入。

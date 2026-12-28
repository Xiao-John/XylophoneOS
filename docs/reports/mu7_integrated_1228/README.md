<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# 常驻桌面启动和重开

[测量方法、构建指纹和各次原始回执](../../work_log/5e21de60_mu7_integrated_startup.md)。
[平铺根清单](manifest.json)列出本目录全部公开材料的摘要。

- [输入核验](inputs.json)记录系统、glibc SDK、Qt Widgets、包、安装盘、
  在册 ELF 和控制器内的应用校验值。`source_inputs` 为 Qt 构建回执中的冻结源码项，
  `runner_inputs` 为测具与配套模块。系统输入、产物和回执均在本地逐项核对。
- [五轮记录](startup.json)保留每轮时序、子进程与代次、消息接收和扫描输出阶段、
  按键处理时延、宿主负载与退出后的逐次资源读数。相同输入归并到输入核验。
  `summary_wall_s` 给出每项墙钟秒数的中位数与最大值。
- [串口摘录](events.txt)保留各轮实际在线 vCPU、显示模式、会话进程、启动与退出、
  首键和资源观察。移除行尾空白，换行为 LF。仅列明本次工作所需的事件。
  原始回执中的日志和帧摘要由本地检查，公开数据保留通过检查的帧名。

`elapsed_wall_s` 以发送会话命令为起点，`durations_wall_s` 对桌面从该起点
计时，对应用从相应 Dock 操作起点计时。`desktop`、`demo`、`notes`、`reopened`
以首个匹配的扫描输出为终点。首次和重开 Notes 使用同一桌面与 Demo、
不同的 Notes 进程。`_to_key` 终点为收到按键处理日志的一刻。
`editor_dispatch_ns` 是客体按键时间戳到编辑器处理的时间，由客体日志报告。
`host_load` 的起点位于测具进程启动前，其 `load_1m` 取自主机一分钟平均负载。

`reported_frame_ns`、`reported_rects`、`reported_stride_bytes` 依次对应测具
准备注销前收集的 QPA 消息。每条的三个字段分别是提交耗时、更新矩形数和行跨度。
`later_frame_reports` 记录其后直至客体关闭的条数。静默构建的组件可能没有
此日志，矩形面积和总传输字节依赖额外观测。

`resources` 依次为空闲物理页、任务和完成项。`after_logout` 与 `after_services`
保留注销和图形服务退出后的各次观察。每次依次执行 `stats`、`ipc-info` 和
图形服务仍在时的 `interactium-resources`，各项值可能来自不同调度时刻。
`after_s` 是本次采样起点距该次恢复检查开始的宿主秒数。

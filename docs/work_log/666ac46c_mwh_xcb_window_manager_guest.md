<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# 666ac46c · MWH 双窗最小化、恢复与关闭后的输入焦点

2026-12-28。沿用[单窗关闭场景](d64dd4cc_mwh_xcb_close_guest.md)的冻结系统
`62da1bacf467cc82` 和原版 /bin/mwh。按该记录中的复建命令执行，复制测试时取本次的
[Linux 客户程序](../../tests/fixtures/mwh/x11_close.c)、
[原生测试桌面](../../tests/fixtures/mwh/x11_close_shell.cpp)和
[运行器](../../tests/mwh_x11_close_guest.py)。先前的单窗用例对应提交 `3f54ff02`。

Ubuntu glibc 和 libxcb 客户程序在同一连接创建两个相互重叠的顶层窗口。
运行器等客户程序阻塞在 poll 后从 QMP 发送按键。每次释放均在 Linux 侧核对
键码、事件目标 XID 及 GetInputFocus。客户程序通过移动窗口通知测试桌面，
后者以 broker 的 PID 和映像代次查询窗口，并用 op26 操作蓝窗。

| 扫描输出 | 桌面观察 | 下一次按键及接收窗口 |
|---|---|---|
| [初始](../reports/mwh_x11_manage_1228/ready.png) | 蓝窗覆盖部分绿窗 | M，蓝窗 |
| [最小化](../reports/mwh_x11_manage_1228/minimize.png) | 绿窗取得焦点，激活已最小化的蓝窗返回 -2 | R，绿窗 |
| [恢复](../reports/mwh_x11_manage_1228/restore.png) | 原蓝窗恢复可见并取得焦点 | C，蓝窗 |
| [取消](../reports/mwh_x11_manage_1228/cancelled.png) | 第一次 WM_DELETE_WINDOW 后蓝窗保留，位置改变 | C，蓝窗 |
| [确认](../reports/mwh_x11_manage_1228/accepted.png) | 蓝窗销毁，旧对象请求关闭返回 -2，原绿窗取得焦点 | Q，绿窗 |

前四帧分别核对 448 × 240 区域的背景、两窗与遮挡关系。最后测试桌面可以先行退出，
仅核对仍存活的绿窗 280 × 160 区域。每档共核对 474,880 个 RGB 像素。
保留单核截图，两档均保存串口和[输入与运行结果](../reports/mwh_x11_manage_1228/runs.json)。
本场景覆盖原生窗口管理协议及 MWH 焦点转交，Dock 菜单交互另行验收。

普通与 ASan/UBSan 两档运行 `python3 -B tests/mwh_x11_protocol_host.py`
及其 `--sanitize` 选项，各通过 12 组协议回归。

[单核串口](../reports/mwh_x11_manage_1228/serial_1.log.gz)与
[四核串口](../reports/mwh_x11_manage_1228/serial_4.log.gz)各记录五次 poll 唤醒。
两档 ELF 与运行库一致，glibc 的 rseq 探测仍返回未支持。Linux 程序、桌面子进程与
测试启动器退出码均为 0，六项桌面资源恢复为零。

| 核数 | 图形服务基线和应用退出后空闲页、任务、完成项 | 启动前和停止服务后 |
|---|---|---|
| 1 | 122669、4、2 | 129432、2、0 |
| 4 | 122668、4、2 | 129431、2、0 |

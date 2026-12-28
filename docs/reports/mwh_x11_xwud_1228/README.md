<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# 在 XOS 查看 Ubuntu xwud 的真实窗口

Ubuntu 22.04 原包的 xwud 1.0.5 读取从
[XOS 桌面扫描输出](../mobius_resident_1227/desktop.png)生成的同一张 XWD 图片。
下图是四核 XOS 客体的 800 × 600 扫描输出。图片内的大号白色箭头属于
原始桌面截图，图外的小号指针来自当前客体。

| 原始尺寸 320 × 200 | 缩放至 400 × 250 | Q 键关窗后 |
|---|---|---|
| ![原始尺寸](normal.png) | ![放大查看](scaled.png) | ![退出](scaled_closed.png) |

首次打开在 (40, 42) 显示，鼠标左键点 (80, 66) 后松开退出。
第二次启动时传入缩放及几何参数，在 (352, 24) 显示，按 Q 键退出。
XOS 逐字节核对图片和周围桌面，独立 Ubuntu/Xvfb 运行同一份发行版程序，
核对窗口几何、标题、输入、退出和整个窗口的 RGB。

| vCPU | XOS | Ubuntu/Xvfb |
|---|---|---|
| 1 | [命令、应用和回收](xos_1.txt) | [输入和窗口 RGB](linux_1.txt) |
| 4 | [命令、应用和回收](xos_4.txt) | [输入和窗口 RGB](linux_4.txt) |

串口文本由原始记录规范化换行、去行末空白和首尾空行，再补终止换行。
其中 XWD 版本错误来自专门提供的错误文件。完整过程见
[工作记录](../../work_log/c6cdc080_mwh_x11_ubuntu_xwud_viewer_and_xlib.md)。

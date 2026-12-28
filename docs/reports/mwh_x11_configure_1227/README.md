# MWH X11 窗口调整与输入

同一份 Linux x86-64 客户程序通过 Ubuntu glibc 和 libxcb 操作单个窗口。
下图为四核 XOS 运行 `DISPLAY=:0` 入口的 800 × 600 原始扫描输出。

| P 键上传彩色像素 | M 键平移窗口，原图保持 | 按住左键拖出窗口并释放，放大后显示背景 |
|---|---|---|
| ![移动前](display_image.png) | ![移动后](display_moved.png) | ![窗口重置](display_cleared.png) |

| D 键重绘 413 × 245 | S 键缩到 239 × 151 并重绘 | Ctrl + Shift + Left 组合键完成后，Q 键松开退出 |
|---|---|---|
| ![重绘大窗口](display_wide.png) | ![重绘小窗口](display_compact.png) | ![释放窗口](display_closed.png) |

XOS 在单核和四核上各执行显式路径与自动选择地址两种连接。每次逐字节
核对八幅扫描输出中覆盖全部新旧窗口的区域。独立 Ubuntu/Xvfb 启动同一份
客户 ELF，通过 XTEST 操作，另行用 GetGeometry 与 GetImage 核验关窗前的
七帧。共比对 28 组整窗 RGB，单独检查四次关窗后的 XOS 桌面恢复和资源回收。

| vCPU | XOS | Ubuntu/Xvfb |
|---|---|---|
| 1 | [输入与退出](xos_1.txt) | [窗口几何和像素](linux_1.txt) |
| 4 | [输入与退出](xos_4.txt) | [窗口几何和像素](linux_4.txt) |

串口文本为原件的派生副本，统一换行为 LF、去除行末空白和首尾空行、补终止换行。
[构建、复验与原件标识](../../work_log/fe80654d_mwh_x11_configurewindow_and_pointer_capture.md)

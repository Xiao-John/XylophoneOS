# MWH X11 的 ZPixmap 像素上传

四核 XOS 在 800 × 600 图形模式下运行原版 Ubuntu libxcb 客户。窗口大小为
320 × 200，左上角位于 (96, 88)。按 A 改变底色，按 P 向窗口上传五个区域，
按 Q 退出。下图直接取自 QEMU 扫描输出。

| 首次 Expose | A 键 | P 键 | Q 键 |
|---|---|---|---|
| ![红色卡片](display_red.png) | ![绿色卡片](display_green.png) | ![上传图像](display_image.png) | ![窗口销毁](display_closed.png) |

两档 CPU 均运行路径连接和 DISPLAY 自动连接。XOS 和独立 Ubuntu/Xvfb
使用同一客户 ELF。每次核对三张完整窗口图，再单独核对 XOS 退出后的桌面。

| 处理器 | XOS 串口 | Ubuntu/Xvfb 串口 |
|---|---|---|
| 单核 | [执行记录](xos_1.txt) | [GetImage 记录](linux_1.txt) |
| 四核 | [执行记录](xos_4.txt) | [GetImage 记录](linux_4.txt) |

文本为串口原件的派生副本，统一换行为 LF、去除行尾空白并补终止换行。
[复验方式与原始记录标识](../../work_log/ccfd15b4_mwh_x11_zpixmap_putimage.md)

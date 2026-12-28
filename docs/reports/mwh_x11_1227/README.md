# MWH 首个 Linux XCB 窗口

四核 QEMU 的 XOS 实际扫描输出。原版 libxcb 从 DISPLAY 选择本地显示 0。
客户窗口位于 (96, 88)，大小 320 × 200。A 改变颜色并填满进度条，Q 销毁窗口。

| 首帧 | A 键后 | Q 键后 |
| --- | --- | --- |
| ![初始](display_red.png) | ![更新](display_green.png) | ![关闭](display_closed.png) |

[输入、独立 Linux 对照和重放](../../work_log/09eb68b1_mwh_x11_linux_xcb_guest.md) ·
[协议与回归](../../work_log/7fea72db_mwh_x11_interactium.md)

# 常驻 Dock 与独立应用窗口

[操作和重建步骤](../../work_log/63776da2_mobius_mu2_resident_dock_and_application_windows.md)。
两组验收分别对应各自的系统、Widgets 构建和安装盘。

- [MU1 连续 20 轮](mu1_twenty.json)保留 22 次启动、每轮身份、时延、回收和未保存保护，
  去掉含宿主路径的 QEMU 参数及未收录的原始 PPM 摘要。
- [MU2 原生程序](mu2_native.json)及[串口](native_serial.txt)记录同一会话的跨进程窗口管理。
  [MU2 Qt 产品](mu2_qt.json)及[串口](qt_serial.txt)记录三个包、四个 ELF、控制器固定摘要、
  窗口操作、应用进程、图形资源和注销。公开 JSON 为派生版本，帧只保留阶段名或取色。
  串口按行转为 LF 并删除行尾空白，原件摘要见工作记录。
- 下列图片直接取自 QEMU 实际扫描输出，未添加标记。完整性由[根清单](manifest.json)校验。

| 画面 | 可核对的行为 |
|---|---|
| [常驻桌面](desktop.png) | 文件、设置、Notes 和 Qt Demo 图标 |
| [窗口菜单](window_menu.png) | Demo 两个独立窗口各有前置、最小化和关闭操作 |
| [Notes 取得焦点](together.png) | 第三个窗口显示，原进程的弹出菜单消失 |
| [移动和缩放](resized.png) | 已输入的字符仍在，右下角留在工作区 |
| [最小化](minimized.png) | 两扇 Demo 窗口均重新露出 |
| [未保存保护](unsaved.png) | 关闭请求交给用户选择保存、丢弃或取消 |
| [单窗退出](sibling.png) | Notes 退出，Counter 关闭，Quick note 继续存在 |

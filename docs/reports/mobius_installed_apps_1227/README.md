# 从安装包到桌面窗口

Palette 在独立的 CMake 项目中构建。两份包使用同一 ID，界面颜色和参数不同。
桌面与控制器预先批准两个确切的包。每次维护完上一轮用过的工作盘后再启动 XOS，
在应用浏览器里点击条目，在应用窗口里点击 Next color，关闭后注销。

| 阶段 | 客体中的观察 |
|---|---|
| [安装 r1](install_catalog.png) | 应用浏览器显示 friends.palette、图标和版本 |
| [打开 r1](install_opened.png) | Sea glass 窗口和临时 Dock 项出现 |
| [升级 r2](upgrade_changed.png) | Night sky 窗口可以切换到第二个颜色 |
| [卸载](remove_catalog.png) | 原入口消失，内置应用仍可见 |
| [映像改动](image_rejected.png) | 控制器拒绝启动，桌面显示错误 |
| [声明改动](descriptor_catalog.png) | 条目禁用，标明文件变化 |
| [图标改动](icon_catalog.png) | 使用默认图标，应用仍能运行 |

[六次启动的测量](runs.json)和[串口节选](serial.txt)为派生记录。
核对了原始回执和 25 份扫描输出，收录七张原始 PNG。导出保留各轮的帧名，
去掉帧及串口的交叉摘要，将共用的产品身份提到顶层。串口按原顺序选取应用、
窗口退出及资源行，统一换行并去掉行尾空白。故障盘上的安装清单在改变字节前核对。
[工作记录](../../work_log/cfe95e09_mobius_mu3_installed_application_catalog_and_ext.md)
给出构建方法、输入及限制。

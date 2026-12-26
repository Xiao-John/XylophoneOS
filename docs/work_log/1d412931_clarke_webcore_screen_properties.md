# 1d412931 · ClarkE WebCore 屏幕属性快照

2026-12-13。负责 `src/ports/webkit/page/screen_properties.patch`、
`tests/fixtures/webkit/screen_properties.cpp` 和本工作记录。沿用 WebCore 的
PlatformScreen 和 ScreenDataMap 接收显示快照，提供软件 sRGB 绘制环境的屏幕属性。

## 实现与边界

以 WPE WebKit 2.54.2 软件锁 `ee50aad7…` 的已准备源码为基线。
`Source/WebCore/Sources.txt` 已选入 `platform/PlatformScreen.cpp`，将其原有的
加锁单例和写时复制路径开放给 XOS。平台 CMake 仅在 `USE_HARFBUZZ=1` 之后
选入 `platform/wpe/PlatformScreenWPE.cpp`。在 XOS 下沿用 WPE 有显示数据时的
查询，跳过依赖 GLib 的 DPI 实现，独立声明 RGBA8 软件输出，采用 sRGB 与标准动态范围。

宿主通过 `PlatformScreen::updateSingletonProperties` 发布完整数据，已持有的
`Ref<const PlatformScreen>` 保持旧值。`collectScreenProperties` 返回当前值的
独立副本。查询沿用 Widget 根视图和 HostWindow 的显示 ID，显示 ID 为零时选
主屏，指定 ID 缺失时沿用上游的首项回退。反色状态来自主屏。空环境无显示数据时，
矩形取未挂接控件的局部边界或空矩形，深度沿用 WPE 的 24 位与每分量 8 位。
此入口供宿主推送数据，显示枚举和窗口的系统事件接入仍由宿主负责。

独立夹具在 `page_owner.hpp` 的线程上初始化 JSC 和 WTF，检查空环境、未挂接
Widget、双显示器的负坐标与工作区、显式及缺省 ID 查询。随后改变主屏、移除
显示器并切换为反色单色显示，验证旧引用、旧数据指针与收集副本的隔离，最后
清空单例。进程成功退出前打印 `XOS_WEBCORE_SCREEN_PROPERTIES_PASS`。

## 验证与交接

在 macOS arm64 上用 Python 3.12.15 的 `TemporaryDirectory` 只复制三个上游
补丁目标，执行 GNU patch 2.8.1 的 `gpatch --batch --fuzz=0 -N -p1 -d "$TMP"`，
从标准输入读取补丁。三文件全部匹配，复核内容与预期逐字节相同，临时目录已回收。
已对照该版 `GraphicsClient.h`、`HostWindow.h`、`FrameView.h`、`Widget.h`、
`ScreenProperties.h` 和 `Headers.cmake` 的查询入口和导出头。

- 补丁 SHA-256 为 `3ee9467c249098ab73445d605c314afbbbc7b7bd03cc185bf270773628b2c15a`。
- 夹具 SHA-256 为 `29cf5638a2f8f167bab44b78bcb2295fc6b729955b299e3e32cb7b4b3d871e1f`。

本组未运行 XOS 编译、链接及客体，也未验证真实已挂接的窗口。下一步由集成组更新
源锁和组件清单，生成同图头文件后运行 `link_component.py --component screen_properties`
的 `--compile-only`，再用完整归档和客体门验证。

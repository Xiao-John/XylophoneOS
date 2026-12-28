<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# cb2a5c38 · ClarkE 视口加载中关闭及迟到回调

2026-12-28。接续[本地页与 Qt 阅读器](5d30c5cc_clarke_webcore_offline_page_and_qt_viewport.md)。
此前阅读器在关窗时等待页线程，页线程则可能仍在等待内嵌图像加载，最多继续
200 次休眠和刷新。加载失败排队的 GUI 回调还会在关闭后请求退出 21。

[页面适配器](../../src/ports/webkit/page/qt_viewport/page.cpp)提供加载、就绪检查和刷新。
[视口](../../src/ports/webkit/page/qt_viewport/view.hpp)在同一所有者线程上以 5 毫秒为间隔
推进加载，保留 200 次上限。独立的条件变量只在停止时唤醒，输入请求继续排队。
停止时唤醒等待、终止批处理、回收线程并丢弃待显示帧。启动和渲染失败都通过
带接收者的 Qt 队列回调上报，交付时再次核验关闭状态。重复启动和关闭后启动均被忽略。

## 验证

macOS 宿主，Apple Clang 21.0.0，Qt Widgets 6.12.0，offscreen 平台。
[测试入口](../../tests/webkit_qt_load_lifecycle_test.py)编译生产视口和
[受控页面适配器](../../tests/fixtures/webkit/qt_load_lifecycle.cpp)，每种情况启动独立进程。
五个进程均确认页对象只构造并回收一次，重复停止安全。

| 情况 | GUI 交付帧数 | Qt 事件循环返回值 |
|---|---:|---:|
| 两次刷新后完成 | 1 | 0 |
| 加载中关闭 | 0 | 0 |
| 首帧已排队时关闭 | 0 | 0 |
| 失败后先关闭再派发 | 0 | 0 |
| 失败时仍运行 | 0 | 21 |

在仓库根运行以下命令，Qt 相关 7 项与 WebKit 宿主全集 116 项均通过。

```sh
python3 -B -W error -m unittest discover -s tests -p 'webkit_qt*test.py'
python3 -B -W error -m unittest discover -s tests -p 'webkit_*test.py'
```

取消在两次引擎调用之间生效。正在进行的同步文件读取、WebCore 调用和析构仍需返回。
本轮未重新链接 XOS Qt 6.8.3 目标与 WebCore，客体加载中关窗、网络导航取消待验。

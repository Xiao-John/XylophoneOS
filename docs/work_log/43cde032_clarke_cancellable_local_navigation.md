<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# 43cde032 · ClarkE 可取消的本地页面切换

2026-12-28。接续[首次加载关窗](e2f9a293_clarke_loading_close_guest.md)。
[阅读器](../../src/ports/webkit/page/qt_viewport/main.cpp)在首帧可见后开放 Help 和 Atlas。
Help 使用内置的无脚本 HTML，显示地址为 `about:reader`。Atlas 重新读取
`/VIEW.HTM`，沿用已有脚本内容摘要检查。两种目标均受原有大小、字体、
来源和离线资源策略约束。地址栏仍只读。F5 重读当前页面，切换中可点击
Cancel 或按 Esc 留在当前页。读取、准备或首次绘制失败时，页脚显示 Load failed。

## 发布与回收

[视口](../../src/ports/webkit/page/qt_viewport/view.hpp)在同一页线程中持有现有页和
一个候选页。新请求按代次覆盖旧请求。内嵌资源最多等待 200 次，每次等待 5 ms，
等待可由取消、替换或关闭唤醒。同步引擎调用需先返回，轮次上限不限定调用本身的耗时。

候选页绘制成功后，GUI 线程检查请求仍有效且图像尺寸匹配，才切换首帧、地址和进度。
页线程等待 GUI 确认，确认后交换页面。撤销或失败则回收候选页并重新绘制原页。
[引擎适配](../../src/ports/webkit/page/offline_viewport.hpp)在单个所有者线程上
共享字体与 WebCore 初始化，最后一页析构才清理线程全局状态。

## 宿主回归

在项目根执行以下命令。

```sh
python3 -B -W error -m unittest discover -s tests -p 'webkit_*test.py'
```

macOS、Apple Clang 21.0.0、Qt Widgets offscreen。宿主全集通过 117 项。
[新增场景](../../tests/fixtures/webkit/qt_navigation.cpp)在真实 Qt 阅读器窗口上
调用工具按钮，向窗口发送 F5 和 Esc，并检查地址栏、当前按钮和视口像素。
测试使用可控制的页面适配器与宿主平台插件，在临时目录提供线程配置头。
目标 WebCore、XOS QPA 与客体线程配置仍需重新编译和实测。

- 初始页滚动 24 像素。取消、读取失败、绘制失败和耗尽等待次数后仍显示原页地址和对应像素。
- 绘制期间以失败请求覆盖在途请求，迟到画面被丢弃。随后 Help、Atlas 往返成功。
- F5 重载期间按 Esc，窗口保留。最后带未完成请求关窗，11 个页面对象全部析构。

另在同一临时 CMake 工程为 navigation_test 设置
`-fsanitize=address,undefined -fno-omit-frame-pointer -Wall -Wextra -Werror`，
以 `UBSAN_OPTIONS=halt_on_error=1` 连续独立运行三次，均输出
`PASS reader navigation, 11 pages reclaimed`。

网络导航、任意地址输入、跨进程页面隔离与同步加载中途抢占仍待后续工作。

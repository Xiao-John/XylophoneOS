# 5d30c5cc · ClarkE 软件 WebCore 离线整页与 Qt 视口

## 输入与重建

接续 [a114080b](a114080b_clarke_software_page_build_1227.md) 的同一份 WPE WebKit
2.54.2 软件图和 [22e39aba](22e39aba_clarke_psl.md) 的平台适配。恢复既有大小写敏感卷、
Ninja 日志和 2006 个 WebCore 对象后，以 `record_archive.py --incremental --jobs 3`
继续执行。编译使用 GCC 16.2.0、静态 XOS glibc SDK、`-Os`、关闭 JIT 的 JSC、
CPU Skia 和包含 WebP mux 的 19 个目标依赖。归档保留成员顺序、thin 成员摘要、
生成绑定和编译器来源。各目标复核同一组配置、脚本、SDK、归档成员与离线平台，
运行器在客体启动前重新读回 FAT32 上的 ELF、HTML 和字体。

[构建与运行步骤](../../src/ports/webkit/page/README.md#静态归档验收)。
[归档回执](../reports/clarke_offline_1228/archive.json) 记录静态归档完成时的状态，
[后续检查](../reports/clarke_offline_1228/results.json) 单列各次链接和客体结果。
可用 `python3 -B -W error -m unittest discover -s tests -p 'webkit_*test.py'`
复跑宿主检查。本轮通过 115 项，包含编译回执、FAT32 读回、Qt 链接来源和扫描输出判定器。

| 归档 | 真实成员数 |
|---|---:|
| WebCore | 2227 |
| PAL | 15 |
| JavaScriptCore | 649 |
| WTF | 173 |
| bmalloc | 168 |

本轮恢复后编译余下的 221 个 WebCore 单元，并生成 PAL 和 WebCore 两个 thin 归档。
二次 Ninja 预演返回无待构建项。使用七个 XOS 离线平台适配单元、上游测试页、
同图产生的 19 个库与 SDK CRT 分组链接。字体与 PSL 来源见对应的 QtBase 源锁。
XOS 系统构建为 `ee6a216738edaae9`，在单核 QEMU 11.1.2 运行，每组测试通过独立工作盘从 xsh 启动。

## 整页

[整页程序](../../tests/fixtures/webkit/local_page.cpp) 让上游 `TestPage.cpp`、
`DocumentWriter`、布局器和 `LocalFrameView::paintContents` 处理工作盘上的 HTML。
起初只启用脚本设置，脚本用例返回 18。上游空客户仍为主帧设置了完整的沙箱限制。
修正后默认页面保留上游空客户配置。仅当启动选中相应脚本样本，且 PAL 计算的内存源
SHA-256 与两个固定样本中对应的值相同，才为该页移除脚本限制。装载完成时核对
脚本位和源隔离位，Cookie 与本地存储保持关闭。资源只允许内嵌数据与本地内存 Blob。
判据包括 DOM 几何和全部 10,800 个像素。
原始页面的底色白、两个矩形分别红蓝。反例只将蓝色规则替换为黄色。
脚本通过 DOM 事件、Promise 和定时器移动、缩小叠层，将其变为绿色并写入完成标记。

[客体串口](../reports/clarke_offline_1228/local_page.serial.log.gz) 记录了同一个
131,088,088 字节静态 ELF 的三次启动。普通页面退出 0，颜色反例退出 11，脚本页面退出 0。
每次 `stats` 的空闲页、任务、完成项均回到 `[129352, 3, 1]`。

## 视口

[页面适配](../../src/ports/webkit/page/offline_viewport.hpp) 由页线程拥有。
Flex 卡片中的两份 2×2 PNG 和 WebP 颜色相同，带半透明绿色及四分之一不透明的黄色，
JPEG 为 4×4 不透明红色。视口使用 XOS 字体、WebCore 元素和实际的 Skia 绘制，
通过 `EventHandler` 投递鼠标与字母键。独立组件还检查按键重复、失焦时拒绝、
尺寸限制、滚动和反向滚动。

第一次运行独立视口时，NPTL 已在退出页线程，字体析构却通过线程局部缓存重建
`ThreadGlobalData`，共享计时器拒绝第二次注册。根据临时诊断目标的调用栈，采用
WebCore 工作线程现有清理次序，先销毁页面对象，再由所有者调用
`threadGlobalDataSingleton().destroy()`，最后退出线程。

[独立视口实测](../reports/clarke_offline_1228/offline_viewport.serial.log.gz)
通过 Flex 布局、标题字形、PNG、WebP、JPEG、DOM 按钮点击与字母键、焦点切换、
576 到 696 像素的重排和 120 像素往返滚动。退出码为 0，回收 25,026 页，
资源恢复到 `[129352, 3, 1]`。

[平台组件实测](../reports/clarke_offline_1228/offline_services.serial.log.gz)
覆盖证书元数据往返、公共后缀查找、拒绝认证挑战和软件图层绘制。
退出码为 0，回收 23,420 页。此用例使用本地数据。

[本地可访问性](../reports/clarke_offline_1228/local_accessibility.serial.log.gz)
验证按钮角色和名称、可编辑字段、标签变更、观察者解绑与缓存清理。
退出码为 0，回收 23,793 页。

[资源策略实测](../reports/clarke_offline_1228/offline_page_strategy.serial.log.gz)
覆盖内嵌数据与内存 Blob、网络和文件拒绝、异步取消和已有平台的保留。
本地策略和已有平台两次执行均退出 0，分别回收 23,903 页与 23,426 页。
有文字的测试页也采用退出前显式清理 WebCore 线程数据的次序。
平台、可访问性、资源策略用例均回到相同资源基线。

## Qt 阅读器

Qt 6.8.3 阅读器使用同一份 SDK 的 Widgets kit。分组链接核对 37 个归档，
静态 ELF 为 153,072,808 字节。GUI 线程接收 QPA 输入。
独立 1 MiB 页线程按顺序处理输入，把预乘 BGRA 位图交给 Qt。
切换书签时按钮立即改变，页眉圆点经 Promise 和 120 毫秒的脚本定时器更新。
空闲时页线程以 50 毫秒间隔处理 WebCore 事件循环。读取页限于固定本地文档。
地址栏只读，书签状态仅在本页存活期间保留。

首次图形启动时，JSC 配置预先固定映射了匿名区顶端，QPA 固定申请的共享缓冲区
遇到地址冲突，返回 -113。图形复测使用 `748dd8ee` 上更新了 QPA 与 Interactium
用户态头的源树 `57d45980480034ff05f5e50b4a263ea97bb0d8a6`。一次授权最多
检查 16 个 64 KiB 位置，内核和客体镜像沿用原版本。各次实际源文件输入摘要见结果记录。

可用 `python3 -B tests/mobius_desktop_snapshot.py --stage clarke_qpa --output "$QPA_SOURCE"`
重放该源树，再给构建和客体运行器传入同一个 `--xos-source "$QPA_SOURCE"`。
共享缓冲区握手通过后，Qt 的 `QThread::start` 报告自定义栈大小接口未实现，页面停在加载中。
改用与独立视口相同的 XOS glibc pthread 属性，明确设置 1 MiB 栈和 4 KiB 保护页，
启动失败时退出，关闭时由 GUI 线程回收页线程并核对返回值。

阅读器第 5 次构建在展开后、关闭流程完成前发生异常退出，尽管九次 QEMU 扫描输出都已满足像素判据，
进程仍以向量 13 结束。系统回收 31,962 页。该次完整串口保留在
[关闭失败记录](../reports/clarke_offline_1228/qt_close_failure.serial.log.gz)。

[同一 ELF 的复跑](../reports/clarke_offline_1228/qt_prior_repeat.serial.log.gz)
正常退出。两次临时诊断运行也都正常。
检查原关闭路径发现，阅读器窗口的成员析构晚于 `app.exec()` 返回，此前仍允许向视口投递帧。
现在 `closeEvent` 先停止输入、唤醒并回收页线程、丢弃未显示的帧，再交由 Qt 关闭窗口。
已经投递的 GUI 回调和正在绘制的页线程均检查停止状态。

调整关闭次序后，第 6 次构建的[首次运行](../reports/clarke_offline_1228/qt_before_idle_1.serial.log.gz)和
[第二次](../reports/clarke_offline_1228/qt_before_idle_2.serial.log.gz)均正常关闭，
[第三次](../reports/clarke_offline_1228/qt_view_failure.serial.log.gz)
在展开后终止，回收 31,963 页。每次均通过 9 帧。
[临时诊断版](../reports/clarke_offline_1228/qt_thread_diagnostic.serial.log.gz) 在调用原始 abort 前记录了返回地址。
目标工具对该诊断 ELF 的解析表明，
`WTF::Thread::create` 调用 `establishHandle` 失败后触发 `RELEASE_ASSERT(success)`。
旧配置最多四个线程，GUI、页面和 QPA 输入已占三个。第 7 次构建在创建 QApplication
前使用现有 XOS SDK 的 `xos_thread_configure(16)`，检查内核返回值并记录所选上限。
该设置只对当前进程生效。第 6 次构建另有两次延长空闲的临时诊断，一次正常结束，
一次等待展开的画面超过 45 秒。临时诊断仅用于定位问题，验收使用正式构建。

通过 PS/2 点击 [页面](../reports/clarke_offline_1228/atlas.png) 的
[书签](../reports/clarke_offline_1228/marked.png) 按钮，等待页眉标记点改变。
将焦点移至地址栏，按 K 后回到页面，书签保持。再次按 K 清除书签，
[收窄至 576 像素](../reports/clarke_offline_1228/compact.png)，按向下键滚动 40 像素，
用 Page down 到达 [页尾](../reports/clarke_offline_1228/footer.png)，再按 Home 并展开。
在两种宽度下分别核对 472 像素高的页面，标题文字和半透明图片的颜色同时参与核对。

第 7 次构建的同一份正式 ELF 从独立工作盘分别冷启动。通过
`--idle-before-close` 选择最后一次展开后保持页面无输入的时长，等待结束才核对该帧。
每次确认 `CLARKE_THREADS budget=16` 和 QPA 的共享帧上传。各次均先关闭阅读器，
资源回到图形服务的 `[122589, 5, 3]`，再停止图形服务并核对 `[129352, 3, 1]`。
紧凑布局下页面的滚动上限是 222 像素。

| 本轮串口 | 额外空闲 | 匹配的扫描帧 | 退出码 | 应用回收页 |
|---|---:|---:|---:|---:|
| [第 1 次](../reports/clarke_offline_1228/qt.serial.log.gz) | 0 秒 | 9 | 0 | 31,187 |
| [第 2 次](../reports/clarke_offline_1228/qt_repeat_1.serial.log.gz) | 15 秒 | 9 | 0 | 30,900 |
| [第 3 次](../reports/clarke_offline_1228/qt_repeat_2.serial.log.gz) | 25 秒 | 9 | 0 | 30,900 |

## 覆盖范围

| 运行项 | 结果 | 验证内容 |
|---|---|---|
| 静态软件引擎 | pass | 锁定归档、生成输入、实际成员数及分组链接 |
| 本地 HTML 与 DOM | pass | 从 FAT32 加载并核对元素几何和整页绘制 |
| 布局、文字、图片 | pass | Flex、字形像素与三种内嵌图片 |
| Qt Widgets 视口 | pass | 实际显示、焦点、点击、按键、宽度切换、滚动和关闭回收 |
| JSC 与 DOM 绑定 | pass | 固定样本的事件、微任务、计时器和样式更新 |
| 内容限制与回收 | partial | 默认禁脚本、源隔离、关闭 Cookie、受限资源、反例与退出回收 |
| 异步导航、HTTP(S)、WebKit2 | not_run | 下一阶段单独验证 |
| 发行与完整浏览器兼容性 | not_run | 另需覆盖真实站点、权限与稳定性 |

## 后续工作

本轮覆盖 XOS x86-64 单进程中的本地页面。浏览器产品的网络提供者、
异步导航取消、跨进程 WebKit2、权限隔离和通用动态页面重绘分别待验。

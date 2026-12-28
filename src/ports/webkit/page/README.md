# ClarkE 的 WebCore 软件绘制

`software_context.patch` 适用于 `../source_lock.json` 锁定的 WPE WebKit 2.54.2。
在 XOS 的 `USE(SKIA)` 配置下，本补丁让覆盖的 WebCore 对象使用 Skia 软件画布、图像、
图案和绘制记录，并去掉这些对象内部对 GL、Ganesh 和纹理图集的依赖。需要 GPU 的渲染
模式与录制参数在入口处拒绝。软件记录保留 `SkPicture`、边界、透明度和缩放信息。

在已核验的源包解包目录运行以下命令。使用 WebCore 生成的头文件和平台配置，以 XOS
C/C++ SDK 编译，并将该配置的目标归档与软件 Skia 一起链接。

```sh
patch --batch --fuzz=0 -p1 -d "$WEBKIT_SOURCE" \
  -i "$XOS_ROOT/src/ports/webkit/page/software_context.patch"
```

绘制夹具 `tests/fixtures/webkit/software_recording.cpp` 使用同一 WebCore 配置。
它链接补丁后的 `SkiaRecordingResult.cpp` 和 `SkiaUtilities.cpp`，以及目标 Skia、
WTF、bmalloc、字体和编码依赖。先把链接结果存为 `software_recording.elf`，并将
ELF、夹具和补丁的 SHA-256 分别记为 `recording_link.json` 的 `elf_sha256`、
`fixture_sha256` 和 `patch_sha256`。客体检查会在启动前核对这些摘要和系统镜像。

```sh
python3 tests/webkit_software_recording_guest.py --target "$RECORDING_OUT" \
  --system "$SYSTEM_OUT" --output "$GUEST_OUT"
```

该夹具检查实际 Skia 录制回放、WebCore 混合模式、四个像素和资源回收。软件归档的图已排除 GPU 专属实现。页面解析、布局和 Qt 视口按 M2 独立验收。

## WebCore 软件构建目标

[软件源锁](source_lock.json) 引用 WebKit 基础源锁，并固定软件补丁、原生共享页补丁的顺序和
SHA-256。准备工具在新目录中验证并展开原档，按顺序零 fuzz 应用补丁，然后安放
基础源锁中的 WTF 平台文件。使用 GNU patch，必要时以 `--patch` 指定其位置。
在大小写敏感的构建卷运行下列命令。

```sh
python3 src/ports/webkit/page/prepare_source.py --archive "$WPE_ARCHIVE" --output "$PREPARED_OUT"
WEBKIT_SOURCE="$PREPARED_OUT/source/wpewebkit-2.54.2"
```

`manifest.json` 绑定源档、各补丁、平台文件和应用日志，成功准备源码后才写入。
在通常的 XOS JSCOnly 交叉配置上启用 `XOS_WEBCORE_SOFTWARE=ON`。
该选项启用静态 WebCore、软件 Skia 和 WebCore 的原生
请求值类型。软件缓冲区的创建和转移沿用上游对象，Canvas 请求加速缓冲区时沿用
WebCore 的软件回退。整页构建的源表选入软件字体、滤镜、绘制和缓冲区对象。GL、
Ganesh、纹理图集及协调合成器由其各自后端处理。

链接器使用 `XOS_SKIA_RASTER_ARCHIVE` 和 `XOS_SKIA_FONTCONFIG_ARCHIVE`。Skia 头来
自同一锁定源包下的 `Source/ThirdParty/skia`，用 `XOS_SKIA_INCLUDE_DIRECTORY` 指定。
在只搜索目标库的配置中提供 ICU 79.1、LibXml2、SQLite3、zlib、HarfBuzz 与
HarfBuzz ICU、Fontconfig、FreeType、PNG、JPEG、[WebP 与 SharpYUV](../webp/README.md)
和 OpenSSL 3 的静态 Crypto 库。宿主生成器
按原有方式从宿主环境获取，Skia 归档和上述依赖均来自 XOS 目标构建。OpenSSL
前缀使用同一 glibc SDK 构建。WebCore 采用上游 OpenSSL 算法及 PAL 摘要实现，
由 `OpenSSL::Crypto` 提供链接依赖。静态软件配置使用上游可缩放解码器，
AVIF 和 JPEG XL 可在提供对应 XOS 目标库后分别由 `USE_AVIF` 和 `USE_JPEGXL` 启用。

[配置器](configure_software.py)以静态 glibc C/C++ kit 和九个已安装的 XOS
目标为输入。ICU、LibXml2、字体、Fontconfig、WebP、Skia 和 Skia 字体管理器的
参数取各自构建目录。SQLite 参数取 `prefix`，OpenSSL 取 `prefix/usr`。将系统
同版的原生共享头和用户态头合入单独的 include 目录，保留 `.h` 和 `.hpp`。
从 XOS 仓库根目录执行，所有输出目录均置于大小写敏感的构建卷。

```sh
mkdir -p "$NATIVE_INCLUDE/xos"
cp src/shared/include/xos/*.h src/shared/include/xos/*.hpp \
   src/user/include/xos/*.hpp "$NATIVE_INCLUDE/xos/"
python3 src/ports/webkit/page/configure_software.py \
  --prepared "$PREPARED_OUT" --build "$WEBKIT_OUTPUT" --sdk-kit "$XOS_SDK_KIT" \
  --icu-target "$ICU_OUT" --xml-target "$XML_OUT" --font-target "$FONTS_OUT" \
  --fontconfig-target "$FONTCONFIG_OUT" --webp-target "$WEBP_OUT" \
  --raster-target "$RASTER_OUT" --font-backend "$BACKEND_OUT" \
  --openssl-prefix "$OPENSSL_OUT/prefix/usr" --sqlite-prefix "$SQLITE_OUT/prefix" \
  --native-include "$NATIVE_INCLUDE" --optimize-size
. "$WEBKIT_OUTPUT/xos/environment.sh"
DEPENDENCY_LIST="$WEBKIT_OUTPUT/xos/dependencies.txt"
```

配置成功后检查 `xos/configure.json` 的 `software_webcore_configured`、实际库和
`ninja_objects`。配置器检查锁、SDK、库生产者、静态库的 ELF 成员、生成的特性头
和编译参数。XOS 软件方案采用 CPU Skia、HarfBuzz、OpenSSL 和静态 JSC，关闭 JIT、
WebAssembly、WebGL、WebGPU 和媒体播放。默认 18 个库不含 XSLT、LCMS、WOFF2、
AVIF 或 JPEG XL 的外部依赖。上例使用 GCC `-Os`，省略 `--optimize-size` 可使用
此前的 `-O0` 配置。更换工具链或安装目录时使用新构建目录。

### 可选的软件图像编码

按[栅格说明](../raster/README.md)用带 mux 的 WebP 构建 Skia 和相应的字体后端。
将上例中的 `WEBP_OUT`、`RASTER_OUT` 与 `BACKEND_OUT` 同时指向这三项输出。
配置器核对编码器对象、SDK、WebP 和字体后端的清单后才打开
`USE_SKIA_ENCODERS`，依赖列表增加第 19 个静态库 `libwebpmux.a`。
切换配置或软件源锁时使用全新构建目录。归档检查同时核对 CMake 缓存、实际
预处理宏和配置记录，链接及客体准入会核对同一套库。单独的编码验证程序与
整页像素验收各自运行。

## 静态归档验收

复用上一步的环境。可先生成头和绑定以便检查单个编译单元，再执行完整归档。
生成脚本还会使用宿主 Perl、Python、Ruby、Bison、gperf 和本地 C 编译器。
`--jobs` 限制 Ninja 的任务数，部分 IDL 脚本自行决定工作进程数。

```sh
ninja -C "$WEBKIT_OUTPUT" -j 2 bmalloc_CopyHeaders bmalloc_CopyPrivateHeaders \
  WTF_CopyHeaders JavaScriptCore_CopyHeaders JavaScriptCore_CopyPrivateHeaders \
  PAL_CopyHeaders WebCore_CopyPrivateHeaders WebCoreGeneratedSources WebCoreBindings
python3 src/ports/webkit/page/record_archive.py \
  --prepared "$PREPARED_OUT" --build "$WEBKIT_OUTPUT" --sdk-kit "$XOS_SDK_KIT" \
  --incremental --jobs 2 --output "$ARCHIVE_OUT"
ARCHIVE_RECEIPT="$ARCHIVE_OUT/archive.json"
```

已有完整图时，省略 `--incremental` 可要求 Ninja 在验收前已无待构建任务。
[记录器](record_archive.py)核对五个库的成员顺序、对象摘要、关键源文件、
生成的 DOM 绑定、编译器依赖与符号。默认的 thin 归档引用构建目录中的对象，
应在清理编译输出前完成链接。旧图的 2205 个 WebCore、12 个 PAL、649 个 JSC
成员只对应 [2026-11-27 的归档回执](../../../../docs/reports/clarke_webcore_full_archive_20261127/manifest.json)。

### 本地页面平台

`build_platform.py` 用同一份配置、生成头和 SDK 编译七个 XOS 平台单元。它从
[QtBase 源锁](../../qt6/source_lock.json)指定的原始压缩包中校验并读取 PSL 查找表、
查找程序、许可证和 DejaVu 字体。运行前保留上面的配置和已生成的 WebCore 头。

```sh
python3 src/ports/webkit/page/build_platform.py \
  --prepared "$PREPARED_OUT" --build "$WEBKIT_OUTPUT" --sdk-kit "$XOS_SDK_KIT" \
  --qtbase-archive "$QTBASE_ARCHIVE" --output "$PLATFORM_OUT"
```

同一输出目录中的 `offline_platform.json`、`libclarke_offline.a` 与
`DEJAVU.TTF` 一起使用。链接器核实七个成员的顺序和目标对象摘要，并将配置、两层源锁、
SDK 和工具链与引擎归档逐项比较。客体运行器向工作盘写入指定的 ELF 和页面资源，
在引导前校验 FAT32 目录、簇链、长度和每个文件的摘要。

### 单组件验收

用 `link_component.py --help` 查看 16 个组件名称。以裁剪复位为例，
生成头和绑定后可以先用 `--compile-only` 代替 `--archive-receipt` 检查编译。
完整验收使用新输出目录并提供实际归档。

```sh
python3 src/ports/webkit/page/link_component.py --component clip_reset \
  --prepared "$PREPARED_OUT" --build "$WEBKIT_OUTPUT" --sdk-kit "$XOS_SDK_KIT" \
  --archive-receipt "$ARCHIVE_RECEIPT" --output "$COMPONENT_OUT"
python3 tests/webkit_component_guest.py --component clip_reset --target "$COMPONENT_OUT" \
  --prepared "$PREPARED_OUT" --system "$SYSTEM_OUT" --sdk-kit "$XOS_SDK_KIT" \
  --configure-receipt "$WEBKIT_OUTPUT/xos/configure.json" \
  --archive-receipt "$ARCHIVE_RECEIPT" --output "$COMPONENT_GUEST"
```

对于 `offline_page_strategy`、`local_accessibility`、`offline_services` 和
`offline_viewport`，链接与运行两条命令都加入 `--platform-target "$PLATFORM_OUT"`。
采用当前软件引擎时，其他组件也可传入同一个平台目标。`offline_viewport` 在页线程上
加载 [viewport.html](../../../../tests/fixtures/webkit/viewport.html)。它检查 Flex
重排、字形着墨、内嵌 PNG、WebP、JPEG 与白底上的透明像素、指针按键、键盘重复、
失焦、视口宽度和往返滚动。单组件记录与整页及 Qt 记录分别保存。

## 本地整页研究

生成头和绑定后，可在编译整套引擎归档之前检查整页夹具和上游 `TestPage.cpp`。
该步骤复核配置、生成头摘要、软件源锁和 SDK，使用实际 WebCore 编译选项。
成功时 `local_page_compile.json` 记为 `compiled_only`，包含两个目标对象及其依赖摘要。
链接和客体验收使用各自的新目录与回执。

```sh
python3 src/ports/webkit/page/link_local_page.py --compile-only \
  --prepared "$PREPARED_OUT" --build "$WEBKIT_OUTPUT" --sdk-kit "$XOS_SDK_KIT" \
  --output "$PAGE_COMPILE_OUT"
```

整页链接使用本轮完整静态归档、同一平台输出和相同的配置。保留原构建路径和
thin 归档的全部成员对象。脚本从构建目录的 `xos/dependencies.txt` 读取目标库，
逐个与配置及归档回执核对。启用图像编码时会同时核对 WebP mux。

```sh
python3 src/ports/webkit/page/link_local_page.py --prepared "$PREPARED_OUT" \
  --build "$WEBKIT_OUTPUT" --sdk-kit "$XOS_SDK_KIT" --archive-receipt "$ARCHIVE_RECEIPT" \
  --platform-target "$PLATFORM_OUT" --output "$PAGE_OUT"
python3 tests/webkit_local_page_guest.py --target "$PAGE_OUT" --sdk-kit "$XOS_SDK_KIT" \
  --archive-receipt "$ARCHIVE_RECEIPT" --platform-target "$PLATFORM_OUT" \
  --system "$SYSTEM_OUT" --output "$GUEST_OUT" --timeout 600
```

前期[静态归档记录](../../../../docs/reports/clarke_webcore_full_archive_20261127/archive.json)
使用显式 `--archive` 传入各依赖，只对应当时的图。当前引擎需要上面的配置、归档与平台。

链接器从真实 WebCore 编译行构建 `local_page.cpp` 与上游 `TestPage.cpp`，用 GNU ld
分组重扫归档，保留 XOS 分段 CRT。查看 `local_page_link.json` 可区分输入、编译、链接
和产物验证各阶段。失败时核对 `link_exit`、实际观察到的未定义符号和输入成员的引用及
定义。链接器中途退出时，符号计数只是已观察的下限。各私有诊断文件最多 4 MiB。
只有成功的静态链接产生 `local_page.elf`。启动前还会核对回执、夹具、SDK、构建脚本、
两层源锁、锁定补丁和平台文件。

整页使用上游 `TestPage.cpp` 加载 HTML，读取 DOM 元素的 CSS 边界，调用
`LocalFrameView::paintContents` 将完整的 120×90 页面绘制到 CPU 位图。客体分别
检查原始红蓝叠层、只改成黄色的反例和启用脚本的第三次执行。反例须在像素比较退出 11。
脚本在禁用 Cookie 的条件下派发 DOM 事件，经 Promise 微任务和定时器改变位置、
宽高和叠层颜色，写入完成标志。每次退出后都要恢复客体资源基线。

上游空客户默认对主帧启用全部沙箱限制。普通页面沿用该配置。仅当调用者明确选择
相应的脚本样本，且 PAL 对内存中已读取的 HTML 计算的 SHA-256 与对应的
`local_page.html` 或 `viewport.html` 固定值相符，才为这个页面移除
`SandboxFlag::Scripts`。页面装入后再次核对脚本位与源隔离位。
离线资源加载器只接收内嵌数据和本页拥有的内存 Blob。

## Qt 离线阅读器

`link_qt_viewport.py` 使用带目标构建回执的静态 Qt Widgets 6.8.3 kit。指定可信
kit 清单的 SHA-256。若需要复现另一份已冻结的系统源，构建和测试同时指定
`--xos-source`，提供该系统的 QPA、工具链文件及 XOS 头。默认使用当前检出。
在完整归档就绪前可用 `--compile-only` 替换下列构建命令里的归档和平台参数。
运行测试的 Python 需要 Pillow。

JSC 在静态初始化时固定映射 XOS 匿名区的顶端，用于其受保护的配置页。
所选 QPA 和 Interactium 用户态头需要支持共享缓冲区的多个候选地址。
加载带文字的页面时，所有者线程在退出前先销毁页面，再通过 WebCore 的
`ThreadGlobalData::destroy()` 释放字体缓存。
阅读器在创建 QApplication 前用 SDK 的 `xos_thread_configure(16)` 选择进程线程上限。
主线程、页面所有者和 QPA 输入线程之外，WebCore 还会在运行中启动后台线程。

```sh
python3 src/ports/webkit/page/link_qt_viewport.py \
  --prepared "$PREPARED_OUT" --build "$WEBKIT_OUTPUT" --sdk-kit "$XOS_SDK_KIT" \
  --widgets-kit "$WIDGETS_KIT" --widgets-kit-sha256 "$WIDGETS_KIT_SHA256" \
  --archive-receipt "$ARCHIVE_RECEIPT" --platform-target "$PLATFORM_OUT" --output "$READER_OUT"
python3 tests/webkit_qt_viewport_guest.py --target "$READER_OUT" \
  --system "$SYSTEM_OUT" --sdk-kit "$XOS_SDK_KIT" --configure-receipt "$WEBKIT_OUTPUT/xos/configure.json" \
  --widgets-kit "$WIDGETS_KIT" --widgets-kit-sha256 "$WIDGETS_KIT_SHA256" \
  --archive-receipt "$ARCHIVE_RECEIPT" --platform-target "$PLATFORM_OUT" --output "$READER_GUEST"
```

Qt 使用主线程。独立的 1 MiB 页线程创建并销毁 WebCore 页面，按顺序消费最多 64 个
待处理输入。Skia 直接向 Qt 的预乘 BGRA 位图绘制，完成后的最新帧交给 GUI 线程。
两个引擎共用取自相同 QtBase 的 FreeType 和 HarfBuzz。构建记录复核 GNU ld 跟踪的
实际静态库。Qt 内部带 `z_` 前缀的 zlib 和 WebCore 的 zlib 分开链接。

运行器经 `interactium-run /PROBE.ELF` 启动该阅读器。该程序打开工作盘上的
`/VIEW.HTM`，地址栏只读。可以点击页面的 Bookmark，按 K 切换相同标记，使用
Compact 和 Expand 调节阅读宽度，通过方向键、Home、End 或翻页键滚动。
Help 打开内置的 `about:reader`，Atlas 返回本地图册。F5 重载当前页，
加载期间可点击 Cancel 或按 Esc 取消。新页面首帧获确认时才切换地址和内容。
客体命令加 `--navigation` 可以在展开后依次点击 Help、Atlas 并核对两页的扫描输出。
此选项与 `--close-loading` 互斥。
按钮状态随脚本立即更新，页眉的标记点则通过 Promise 和 120 毫秒定时器更新。
空闲期间页线程每 50 毫秒处理一次 WebCore 事件循环，观察 DOM 和样式更新。
操作期间用 QEMU 扫描输出检查页面重排、字形、图片、脚本状态与页尾，关闭时检查
应用和图形服务回收。阅读器限于固定的离线文档。网络导航、跨进程 WebKit2 与
通用动画帧调度另行验收。
复跑时可在新的输出目录中给客体命令加上 `--idle-before-close 15`，让页线程在最后一次
展开后继续运行 15 秒，再核对扫描画面并关闭。
另取新的输出目录，改用 `--close-loading` 可检查加载期间的关闭流程。运行器等待
阅读器标题栏和居中准备提示实际出现，再点击 Close。检查整段串口未发布页面帧、
阅读器退出码为零以及两次资源回收。此选项与展开后的空闲等待互斥。

## 原生共享页

软件源准备入口按源锁同时应用原生共享页补丁。
[原生 ABI 和共享页生命周期](shared_memory_xos.md)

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

```sh
cmake -S "$WEBKIT_SOURCE" -B "$WEBKIT_OUTPUT" -G Ninja \
  -DPORT=JSCOnly -DXOS_WEBCORE_SOFTWARE=ON -DENABLE_STATIC_JSC=ON \
  -DCMAKE_TOOLCHAIN_FILE="$XOS_WEBKIT_TOOLCHAIN" \
  -DOPENSSL_ROOT_DIR="$XOS_OPENSSL_PREFIX" \
  -DXOS_SKIA_INCLUDE_DIRECTORY="$WEBKIT_SOURCE/Source/ThirdParty/skia" \
  -DXOS_SKIA_RASTER_ARCHIVE="$SKIA_RASTER_A" \
  -DXOS_SKIA_FONTCONFIG_ARCHIVE="$SKIA_FONTCONFIG_A"
cmake --build "$WEBKIT_OUTPUT" --target WebCore
```

`XOS_WEBKIT_TOOLCHAIN` 使用同一 glibc C/C++ kit 的 C/C++ 驱动和 sysroot，提供上述目标
库的 CMake 搜索根。编译器和原生 ABI 头的布置沿用
[JSCOnly 配置](../README.md#原生-llint-布局生成)。明确关闭 JIT、WebAssembly、采样
及宿主动态依赖搜索。软件配置在生成绑定前关闭 WebGL 和 WebGPU。重用早期的
CMakeCache 时，将 `ENABLE_WEBGL` 和 `ENABLE_WEBGPU` 两项设为 `OFF`。

## 静态归档验收

锁定软件源包含图像编码的栅格入口和 CSS 自定义函数登记的直接头文件依赖。
正式 `WebCore` 目标已生成完整 thin archive，WebCore、PAL 与 JSC 的成员数
依次为 2205、12、649。通过 `ar t` 查看成员，归档依赖构建目录内的目标对象。
实际配置、归档 SHA-256 和恢复验证见
[静态归档回执](../../../../docs/reports/clarke_webcore_full_archive_20261127/manifest.json)。

## 本地整页研究

使用同一份已准备源码、静态 glibc C/C++ kit 和保留了编译数据库的 Ninja 构建目录。
默认归档回执来自 [2026-11-27 的静态构建](../../../../docs/reports/clarke_webcore_full_archive_20261127/archive.json)。
新构建需给两个命令传入同一份匹配的 `--archive-receipt`，其中包含五个引擎归档、工具生成的
编译数据库、CMake 缓存、Ninja 图、源清单、SDK 和配置的实际记录。保留原构建路径和 thin
归档的所有成员对象。把同一 SDK 生成的外部依赖的绝对路径各写一行放入
`$DEPENDENCY_LIST`。需要 ICU 的 data、uc、i18n，Skia 的 raster、fontconfig，
HarfBuzz 及 ICU 桥、Fontconfig、FreeType、LibXml2、SQLite3、zlib、PNG、JPEG、
WebP、WebP demux、SharpYUV 和 OpenSSL Crypto。库名见 `link_local_page.py` 的
`dependencies`。引擎和 SDK 库由工具按清单选入。

```sh
set --
while IFS= read -r library; do
    set -- "$@" --archive "$library"
done < "$DEPENDENCY_LIST"
python3 src/ports/webkit/page/link_local_page.py --prepared "$PREPARED_OUT" \
  --build "$WEBKIT_OUTPUT" --sdk-kit "$XOS_SDK_KIT" --output "$PAGE_OUT" "$@"
python3 tests/webkit_local_page_guest.py --target "$PAGE_OUT" --sdk-kit "$XOS_SDK_KIT" \
  --system "$SYSTEM_OUT" --output "$GUEST_OUT"
```

链接器从真实 WebCore 编译行构建 `local_page.cpp` 与上游 `TestPage.cpp`，用 GNU ld
分组重扫归档，保留 XOS 分段 CRT。查看 `local_page_link.json` 可区分输入、编译、链接
和产物验证各阶段。失败时核对 `link_exit`、实际观察到的未定义符号和输入成员的引用及
定义。链接器中途退出时，符号计数只是已观察的下限。各私有诊断文件最多 4 MiB。
只有成功的静态链接产生 `local_page.elf`。启动前还会核对回执、夹具、SDK、构建脚本、
两层源锁、锁定补丁和平台文件。

夹具通过 WebCore 的测试页加载本地 HTML，检查两个 DOM 元素的 CSS 边界并调用
`LocalFrameView::paintContents` 绘制到 CPU 位图。客体分别读回原 HTML 和只改
叠层颜色的 HTML。第二次应到达像素检查、退出码为 11，两个进程退出后资源均须
回到基线。实际整页链接报告软件平台符号缺口，客体未运行，Qt 视口另行验收。

## 原生共享页

软件源准备入口按源锁同时应用原生共享页补丁。
[原生 ABI 和共享页生命周期](shared_memory_xos.md)

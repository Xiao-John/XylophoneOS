# a114080b · ClarkE software page build 1227

2026-12-27，#699 合入点 `ad6aca11`。系统取主线工作组的 `4d9fa96d`
静态快照，使用 `--quiet-demos-on-launch`。同一轮从 glibc 2.44 和已核验的
GCC 16.2.0 输入重建 x86-64 静态 C/C++ SDK。主机为 macOS arm64，
大小写敏感 APFS，Python 3.12.15、CMake 4.4.4、Ninja 1.13.2、
GNU patch 2.8.1、QEMU 11.1.2。

## 本组改动

[整页入口](../../src/ports/webkit/page/link_local_page.py)增加
`--compile-only`，在上游头文件和 DOM 绑定生成后即可编译实际的
`local_page.cpp` 与 `TestPage.cpp`。与组件入口共用软件图、缓存和
C++ 驱动检查，归档记录器沿用同一份配置检查。编译单独写
`local_page_compile.json`，拒绝组合使用链接参数，保留两份对象与实际头依赖的摘要。
整页静态链接仍要求五个引擎归档和对应的外部库。

[栅格客体](../../tests/webkit_skia_raster_guest.py)接受
`--webp-target` 和 `--sdk-kit`，复核带 mux 的 WebP、Skia 对象集合、
SDK 和探针源码，再将两份目标 ELF 写入 FAT 并读回。分别执行 WebPMux 和
Skia 编码探针，核对完整标记、退出 0 和资源回到运行前计数。
[栅格说明](../../src/ports/webkit/raster/README.md)、
[页面说明](../../src/ports/webkit/page/README.md)列出命令和目录约定。

`python3 -B -W error -m unittest discover -s tests -p 'webkit_*test.py'`
通过 98 项。新增覆盖整页双编译单元、变动的 SDK 树、上游编译错误、模式冲突、
两个编码探针的来源，以及缺标记、重复执行、故障退出和资源变化。

## 实际输入和构建

`python3 -B src/ports/webkit/page/prepare_source.py --archive "$WPE_ARCHIVE" --output "$PREPARED_OUT" --patch gpatch`
验证 49,565,492 字节的 WPE WebKit 2.54.2 发行包。
17 份基础补丁和 31 份软件补丁全部通过，日志没有偏移记录，另安装 3 个 WTF 平台文件。
ICU 79.1 的源码、签名和 KEYS 经 `prepare_target.py` 独立核对后再由目标构建器复验。

| 输入或清单 | SHA-256 |
|---|---|
| 系统 `da5084a6fb8b565e` 清单 | `9eac2432e3a14b80bd29b2dfbffbb8376414f66b686459ffc2da3bf9d80bd86a` |
| 启动 ISO | `4d668ed7ae2ac6f2ff1d43ae2aed6ae9a44b0377cf309afe69bfbc237aef9870` |
| C/C++ SDK 清单 | `9bd27efae657fa4bbc38fff4602f26f82e53f664c09a5363d6084f50efcc64b1` |
| SDK profile | `48a1366917b9f7d931d65ed6579921abb5495c253d7857bb6817866e87bc9d4c` |
| SDK 树 | `add229a6d7e26fc1bae418c904ad8a2edfc5eb11decc40f02875a9635eb0572e` |
| WPE 源包 | `f3284e19e47fcb5ac8c63c2e1c113dbd65b2423eb8a545f5b345707829004f56` |
| 软件源锁 | `b47ca45c5216af6a01c5bd694a50461c2ce0ac04c8ae8f4d506c2f6d5e8f4459` |
| 源准备清单 | `11992253b533670cc748df9579ddca81a2084f94d994331e8d672356c4dc0974` |
| 补丁日志 | `121d063a333f09acda02fff9b19270d6a8f39aadb40320e413f3f97c1f3850e0` |

按 [ICU](../../src/ports/webkit/icu/README.md)、
[WebP](../../src/ports/webkit/webp/README.md)、
[SQLite](012f8e53_clarke_software_sqlite_target.md)、
[OpenSSL](39880034_clarke_software_graph_qualification.md)、
[字体](../../src/ports/webkit/fonts/README.md)、
[LibXml2](../../src/ports/webkit/libxml2/README.md) 和
[Fontconfig](../../src/ports/webkit/fontconfig/README.md) 的构建命令执行。
所有构建使用同一 kit，WebP 启用 `--with-mux`，字体与 XML 选用
`--icu-target`。支持并发的包用 3 个编译任务，Skia 用 2 个。

| 目标清单 | SHA-256 |
|---|---|
| ICU 79.1，205 个安装头 | `e1deb514ea3a36466c8a4c8a613f833290eb94bc35005dd13494dafdc4396a3b` |
| WebP 1.6.0，带 mux | `f792328dff0fad92e3c5d7de654c47a89008a73bd97433824d82222dd73ec578` |
| SQLite 3.54.1 | `66f0dda67bce38d2f4b136b11ee415b296785ec6079f65ab93ba51e165500ace` |
| OpenSSL 3.5.9 | `d723f40ac0783c7651c3c7bf1d775917fb700ccdc7a471b3bb5e14e1ee2939bd` |
| QtBase 6.8.3 的 FreeType 和 HarfBuzz | `69df5459ba1b6944baa4f328d2de352d11a7cf36468d5368f8c759867246e112` |
| LibXml2 2.15.4 | `ae3ea2bfca0930e7cbee3a89676b2676d7cfdb80e0035232518b57bfe33a9922` |
| Fontconfig 2.16.0 | `a62aa41f7080e2e78d3fcdb8fe65d85ac97ae35792b98b0775056f8f2c38417b` |

## 客体结果

依照上表对应说明运行 `qt6_sdk_probe.py` 的 ICU 和 SQLite 探针，分别将
`boot_smoke` 的默认日志目录设置在独立输出下。OpenSSL 用系统快照作为
`--system-source`，另执行 `webkit_xml_guest.py` 和 `webkit_fontconfig_guest.py`。
下列各进程退出后资源均恢复为 `free=129367 tasks=3 completions=1`。

| 证据 | 观察结果 | 客体回执 SHA-256 |
|---|---|---|
| ICU | NFC、德文大写、英文词边界和排序，返回 0 | `c6c9ffc8592a8548477d3765a039e36f172f657f3b60a47411feee5a9c3ad6b6` |
| SQLite | 互斥争用得到 busy，内存事务提交和回滚均读到两行、合计 42 | `e556316ab68f3164d1604cacd6142a75c22f9f6ca8afd2f1cb0b7ec2d803601b` |
| OpenSSL | TLS 1.3 受控交换、主机名拒绝，关闭硬件熵时启动返回 127 | `158000bc53f5e3d7edff7d839ae18252d401f0122fa5a30c1d921f02cd94aca2` |
| LibXml2 | 合法输入返回 0，错误闭标签返回 2，查找时拒绝目标前缀外的头 | `0a0821eaf3ff18cb11dae2281076110002b389051597dc1a45d553af3f3c2532` |
| Fontconfig | 以 sans-serif 匹配 DejaVu Sans 的 U+03BB，空目录返回 5 | `82d8661bf435b82991d6d2f826908211cdccc8b65e84d4aaa1d3a4f9c2633c40` |
| Skia 软件栅格及编码 | 12×10 栅格、FAT 文件流、字体与缺失字体，以及 WebPMux 和三种编码格式 | `0d2ac4a897dcc1468abeac9591c3dd061cedb485b2a3760e25a71bea35b31e44` |
| Skia 字体后端 | DejaVu Sans，字形 848、着墨 107 像素，空目录返回 5 | `d2a099dbccc0c16c6f1a2256a950600ee7d830a3db73a228bf41c3adbb56b459` |

按[带编码的构建和客体命令](../../src/ports/webkit/raster/README.md#可选的-jpegpng-和-webp-编码)
重建 524 个 Skia 源文件。栅格与字体后端的清单 SHA-256 分别为
`93d5bfa2367ed8c9f79533c5048b3b99c54ef8f81e25a228c635a2d18acd6131` 和
`05c105943221586a1838ff63a332343ade0e10b9e1b2cb6d157a4d307a79d7c1`。
在同一客体依次收到 `XOS_WEBP_MUX_PASS` 和
`XOS_SKIA_ENCODERS_PASS png=rgba jpeg=444 webp=lossless-icc empty=rejected`，
各返回 0。前者核对 2×2 无损像素和 XMP 元数据，后者验证 16×16 PNG、JPEG、
无损 WebP 的颜色、ICC 和空输入。FAT 字体绘制另得到字形 59、50、54，着墨
275 像素，缺少文件时返回 3。

## 重新配置软件引擎

按[软件页面说明](../../src/ports/webkit/page/README.md)取同一份已准备源，
以 `configure_software.py --optimize-size` 配置 thin 归档、GCC `-Os`、
统一源最多 2 个文件、静态 JSC、CPU Skia 和编码器。配置器逐个核验 19 个外部库，
包括 `libwebpmux.a`。配置回执 SHA-256 为
`7581e3bdbdcad1605eec704664d8378fe4d3c769ae2649391929c1d6a87799e1`。
Ninja 图列出 WebCore 2227、PAL 15、JSC 649、WTF 173、bmalloc 168 个对象。
生成头和绑定的 5684 步全部完成。

执行 `link_local_page.py --compile-only` 和
`link_component.py --component "$name" --compile-only` 的全部 14 个选择，
均使用上述配置和 SDK，分别写入新目录。15 个回执为 `compiled_only`，
共 18 个编译单元，零诊断字节。页面夹具与上游 `TestPage.cpp` 各有
1145 和 1163 个实际依赖，整页编译回执 SHA-256 为
`b046b68d6b36c2ab978a9832bb47b93041a1eea0ea511a3f45e716526737d363`。
以目录名（`local_page` 或组件名）映射到各自编译回执的 SHA-256，
按键排序、JSON 分隔符用逗号和冒号、不加空白，再算 SHA-256 得
`62ac8ee0874cfe7cbf0b6f4e84aed669b3946716ca0ccaed812bf5c7d9356886`。

对这些夹具涉及的 WebCore 和 PAL 平台实现也单独执行了语法检查。从实际
`compile_commands.json` 选择 36 个编译单元，保留生成的统一源、目标驱动和原有
配置，把 `-c` 替换为 `-fsyntax-only` 并移除 `-o` 及其参数，36 项均通过。
包括离线加载、字体、键盘、图像资源、网络状态、辅助功能、剪贴板、显示和绘制。
此检查不产生供归档用的对象。

`record_archive.py --incremental --jobs 3` 在 bmalloc 和 WTF 完成后中断，
再向同一 Ninja 图传入 `--incremental --jobs 5` 续编。整页链接和 DOM、CSS 几何
与像素客体等待本轮完整归档。Qt 视口单独验收。

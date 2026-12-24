# f59aab92 · ClarkE 的静态 Skia 编码器

2026-12-14。导航线负责
`src/ports/webkit/raster/{build_target.py,CMakeLists.txt,README.md}`、
`tests/fixtures/webkit/skia_encoders.cpp`、`tests/webkit_skia_encoders_test.py`
及本记录。使用同一 SDK 的 WebP mux 目标启用锁定上游 JPEG、PNG 和 WebP
编码器，添加回读和错误路径探针。主代理负责字体后端、页面接入、目标构建、
客体与提交。

## 实现与边界

WPE WebKit 2.54.2 的 `Source/ThirdParty/skia/CMakeLists.txt:868–884`
定义了两组源文件。默认使用三个关闭编码的单元。给栅格构建器传入
`--webp-target` 后，选择 `SkEncoder`、`SkICC`、`SkJPEGWriteUtility`、
`SkJpegEncoderImpl`、`SkPngEncoderBase`、`SkPngEncoderImpl`、
`SkWebpEncoderImpl`。既有 QtBase 6.8.3 的 libjpeg-turbo、libpng 与 zlib
满足 JPEG、PNG 写入需求。用 `x86_64-elf-nm -g --defined-only -P` 对照
锁定实现及目标库，10 个 JPEG、22 个 PNG 写入路径引用的 C API 均有定义。

WebP 的带色彩配置编码分支使用 libwebpmux，复用 5781288c 的
`load_mux_target` 和 `verify_mux_target` 在构建前后检查输入。CMake 显式绑定
同一前缀的头文件和三个静态库。目标保留 WebP 上游两份声明，继续使用
Skia、libpng、libjpeg 和 zlib 原有许可。回执新增格式列表、WebP 目标回执摘要、
核验脚本摘要和编码探针。生成的源表也在构建前后核对。

`verify_encoder_archive(library, enabled)` 逐个读取 GNU ar 成员，核对 x86-64
可重定位 ELF 头和模式对应的完整对象名集合，并返回成员数供构建器与源表比对。
对象名和架构校验用于发现混合、旧档及缺件。实际像素结果由独立探针验证。
探针调用与 `ImageUtilitiesSkia.cpp:112–128` 相同的流式 API，显式调用
Skia 的 PNG、JPEG 解码器与 libwebp 的 RGBA 解码器。WebP 源像素携带 sRGB，
回读时检查 ICCP 块及其 ICC 文件签名。失败退出码 1 至 4 分别对应 PNG、JPEG、
WebP 和空输入检查。该探针覆盖静态软件栅格层，页面调用由 WebCore 独立验收。

## 已执行的检查

- Python 3.12.15 执行 `python3 -B tests/webkit_skia_encoders_test.py -v`，
  四组通过。含两个模式、缺失单元、混入另一模式、重复对象、错误架构和
  缺少 mux 的 WebP 回执。后者在创建输出目录前拒绝。
- 对已准备的 WPE 2.54.2 源直接调用 `write_sources`，逐项对照上游 CMake
  两分支。默认 520 项，生成表与已有构建逐字节一致。启用时 524 项。
  本机现存的 520 成员 `libskia_raster.a` 通过默认核验，传入启用配置时拒绝。
- 从摘要已复核的 libwebp 1.6.0 归档提取 `mux.h` 与现有目标头放入同一
  临时目录，使用 glibc C++ SDK 包装器执行
  `x86_64-elf-g++ -std=gnu++20 -fsyntax-only`，版本 16.2.0。
  探针通过语法检查，GCC 提示忽略上游 Clang 属性。独立临时目录已回收。
  夹具 SHA-256 为 `4ff3276ef6ce96ff484bdf61ef2ca28658ce793fe2e5cab8856629fd39a89994`。

## 交接

完整交叉构建、客体运行和页面集成由主代理接续。按
[栅格构建说明](../../src/ports/webkit/raster/README.md) 使用带 mux 的 WebP 目标，
构建后以 `tests/qt6_sdk_probe.py` 执行 `cmake/skia_encoders_probe`。核对
`XOS_SKIA_ENCODERS_PASS`、退出 0 和客体资源，再复核字体后端及页面图对同一组
输入的绑定。本记录中的宿主检查未执行目标链接和客体。


## 2026-12-22 消费端复核

字体后端经 `raster/encoder_inputs.py` 检查目标归档成员与摘要、WebP 清单、
SDK 及配置，并复验构建期间使用的同一份安装。新增宿主夹具对照启用和默认模式，
覆盖缺字段、格式不全、SDK/配置不符、成员数不符、摘要变化及缺少参数。
Python 3.12.15 运行 `python3 -B tests/webkit_skia_encoders_test.py`，5 项通过。
未重建真实 Skia、字体后端或运行编码客体。

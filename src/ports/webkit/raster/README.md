# ClarkE 的 Skia 软件栅格前置

从 WPE WebKit 2.54.2 锁定归档编译 Skia 的 CPU 源，按上游默认源表保留软件
绘制、文本和颜色处理。目标使用本地 glibc C/C++ SDK，复用已验 FreeType。
PNG/JPEG 从已锁 QtBase 6.8.3 的原始 C 源构建，png 链接锁定 zlib。
Skia 的 POSIX 选择是显式的，字体管理器用上游可注入字体数据的空目录实现。

宿主使用匹配 SDK 的 Linux ARM64 GCC、CMake、Ninja。`FONTS_OUT` 指字形依赖
验收使用的前缀与回执目录。客体入口使用从同一提交重建的 `SYSTEM`，需要 QEMU。

```sh
python3 src/ports/webkit/raster/build_target.py --webkit-archive "$WPE_ARCHIVE" \
  --qtbase-archive "$QTBASE_ARCHIVE" --zlib-archive "$ZLIB_ARCHIVE" \
  --font-target "$FONTS_OUT" --sdk-build "$GLIBC_BUILD" \
  --sdk-profile "$GLIBC_CXX_PROFILE" --output "$RASTER_OUT"
python3 tests/webkit_skia_raster_guest.py --target "$RASTER_OUT" \
  --system "$SYSTEM" --font-target "$FONTS_OUT" --output "$GUEST_OUT"
```

验收以静态 Skia 产生的实际 12×10 像素为准，包含白底、裁剪蓝块和重叠红块。启动前
从 FAT 读回目标 ELF，出口核对资源。Qt 视口、WebCore 页面、编码图像解析和 GPU 路径
各自验收。随目标保留组件声明和原始成员摘要。

使用 `--font-target` 还会在同一 FAT 盘测试 8,192 字节定位读、短尾读、EOF、偏移
上界和文件位置保持。`SkFontMgr::makeFromFile` 从锁定的 DejaVu 字体绘制 `XOS`，
核对字体、字形、像素与缺失文件退出。XOS 的 `sk_qread` 通过既有 `pread` 补齐短读，
仍接受原生文件服务的上界与错误。该路径由 [客体记录](../../../../docs/work_log/e55d60c9_clarke_skia_file_stream.md) 绑定。
## Fontconfig 字体后端

`src/ports/webkit/raster/build_font_backend.py` 使用锁定 WebKit 源和已经绑定的 CPU
栅格、Fontconfig、FreeType、LibXml2、C 与 C++ SDK，导出上游 Skia 字体管理器
目标对象、`libskia_fontconfig.a` 与探针 ELF。XOS 的字体可读性检查沿用实际字体
装载使用的定位文件流。

组合使用当前 C 头文件、CRT、libc、libm 和终端支持，复用冻结栅格 SDK 的 C++ 头、
libstdc++ 与 unwind 运行库。回执同时记录两个 SDK。完整 WebCore 应用仍以重新构建
并统一绑定的 C/C++ SDK 作为交付输入。

```sh
python3 src/ports/webkit/raster/build_font_backend.py --webkit-archive "$WPE_ARCHIVE" \
  --raster "$RASTER_TARGET" --fontconfig "$FONTCONFIG_TARGET" --fonts "$FONT_TARGET" \
  --xml "$LIBXML2_TARGET" --cxx-sdk "$RASTER_GLIBC_SDK" --c-sdk "$FONTCONFIG_GLIBC_SDK" \
  --output "$FONT_BACKEND"
python3 tests/webkit_fontconfig_guest.py --target "$FONT_BACKEND" \
  --font-target "$FONT_TARGET" --system "$SYSTEM" --output "$GUEST_PROOF"
```

客体验证通用字体族、按语言查找、真实希腊字形栅格、缺失码点和空 FAT 字体目录，
并比较程序退出前后的资源。整页布局和 Qt 视口各自验收。

## 使用重新构建的 glibc C++ SDK

先用相同 SDK 和配置构建 [ICU](../icu/README.md)，接着在
[字形库](../fonts/README.md)、[LibXml2](../libxml2/README.md) 和本页的
`build_target.py` 命令中统一使用 `--icu-target "$ICU_OUT"`。该目录同时包含
ICU 的 `install/` 和 `manifest.json`。栅格构建器复核三库与头文件、字体构建输入、
FreeType 归档目标架构及 QtBase 6.8.3 的完整 FreeType 头文件树。
省略该参数时仍逐字节比对原有 SDK 树摘要和已验收的字体清单。

## 可选的 JPEG、PNG 和 WebP 编码

用同一套 SDK 和配置按 [WebP 说明](../webp/README.md) 构建带 `--with-mux` 的
WebP 1.6.0。将含 `manifest.json` 和 `prefix/` 的输出目录传给
`--webp-target`，并为栅格目标指定新目录。

```sh
python3 -B src/ports/webkit/raster/build_target.py --webkit-archive "$WPE_ARCHIVE" \
  --qtbase-archive "$QTBASE_ARCHIVE" --zlib-archive "$ZLIB_ARCHIVE" \
  --font-target "$FONTS_OUT" --sdk-build "$GLIBC_BUILD" \
  --sdk-profile "$GLIBC_CXX_PROFILE" --icu-target "$ICU_OUT" \
  --webp-target "$WEBP_MUX_OUT" --output "$RASTER_ENCODERS_OUT"
python3 -B tests/webkit_skia_encoders_test.py
python3 -B tests/webkit_skia_raster_guest.py --system "$SYSTEM" \
  --target "$RASTER_ENCODERS_OUT" --font-target "$FONTS_OUT" \
  --webp-target "$WEBP_MUX_OUT" --sdk-kit "$XOS_SDK_KIT" --output "$GUEST_OUT"
```

默认目标沿用上游关闭编码的 520 个单元。传入 WebP 目标时，构建器选用
`USE_SKIA_ENCODERS` 对应的七个单元，共 524 个。JPEG 和 PNG 复用本目标的
libjpeg、libpng 和 zlib。静态链接 WebP 时依次使用 libwebpmux、libwebp、
libsharpyuv。发布回执前复核 WebP 安装、SDK、全部静态库成员的目标架构及
编码器对象集合。保留 WebP 的 COPYING 和 PATENTS 及原有栅格许可。

启用时，`manifest.json` 新增 `encoding_formats`、`webp_target_manifest_sha256`
和 `webp_verifier_sha256`，并将探针源码和 ELF 列入 `artifacts`。更换栅格目标
后要用该回执重建字体后端并重新配置 WebCore。构建字体后端时将 `--raster`
改指向 `"$RASTER_ENCODERS_OUT"`，并增加 `--webp-target "$WEBP_MUX_OUT"` 和
`--sdk-profile "$GLIBC_CXX_PROFILE"`。三处必须使用同一份带 mux 的 WebP 构建。

客体入口同时传入 `--webp-target` 和 `--sdk-kit` 时，核对带 mux 的安装、
同一份 SDK 与栅格归档。将两个探针分别写入 FAT 再读回核对摘要。
先执行原有栅格与可选字体检查，再运行 WebPMux 和 Skia 探针。
`report.json` 的 `encoding.checks` 分别记录两个进程的结果。

探针在内存中编码 16×16 色块。PNG 和无损 WebP 解码后按 RGBA 逐字节核对，
并检查 WebP 容器中的 ICC 配置。JPEG 使用质量 100 和 4:4:4 采样，逐像素检查
RGB 各通道误差不超过 5 及 alpha 为 255。最后用空像素图检查三个编码器都返回
失败且未写入字节。客体要求依次收到 `XOS_WEBP_MUX_PASS` 与完整的 `XOS_SKIA_ENCODERS_PASS` 结果行，两个进程均退出 0 且资源恢复。网页画布导出另验。

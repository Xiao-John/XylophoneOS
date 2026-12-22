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

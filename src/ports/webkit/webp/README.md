# XOS WebP 静态依赖

[WebP 1.6.0](https://developers.google.com/speed/webp/docs/compiling) 使用与 WebCore
相同的 XOS glibc C/C++ SDK 和 x86-64 工具链。两种配置都保留上游 pthread 支持。
XOS 的 pthread 由 libc 提供，目标编译器省去宿主专用的 `-pthread` 开关。
命令行工具及其宿主依赖均关闭。

## 选择构建目标

默认图继续链接 `libwebp.a`、`libwebpdemux.a` 和 `libsharpyuv.a`。
其中 `libwebp.a` 已有编码和解码函数。独立的 `--with-mux` 配置再安装
`prefix/lib/libwebpmux.a` 和 `prefix/include/webp/mux.h`，并链接
`webp_mux.elf`。为所选配置指定一个新的输出目录。

```sh
python3 src/ports/webkit/webp/build_target.py --archive "$WEBP_ARCHIVE" \
  --sdk-build "$XOS_SDK_KIT/sdk" --sdk-profile "$XOS_SDK_KIT/profile.json" \
  --output "$WEBP_OUT"

python3 src/ports/webkit/webp/build_target.py --archive "$WEBP_ARCHIVE" \
  --sdk-build "$XOS_SDK_KIT/sdk" --sdk-profile "$XOS_SDK_KIT/profile.json" \
  --with-mux --output "$WEBP_MUX_OUT"
```

两个命令分别对应两种配置。CMake 中库的开关为 `WEBP_BUILD_LIBWEBPMUX`，
命令行工具的开关为 `WEBP_BUILD_WEBPMUX`。WebKit 自带的 `FindWebP.cmake`
使用 `WebP::demux`、`WebP::mux`，后者的库路径变量为 `WebP_MUX_LIBRARY`。
静态链接时将 mux 和 demux 放在 WebP 前面，SharpYUV 放在 WebP 后面。

## 消费端核验

需要复用功能的构建脚本可从本目录导入 `mux_target.py`。参数为本次目标的
输出目录、SDK 构建目录及 SDK 配置文件，均用 `pathlib.Path` 表示。

```python
from mux_target import load_mux_target, verify_mux_target

receipt = load_mux_target(webp_target, sdk_build, sdk_profile)
prefix = webp_target / 'prefix'
# 在消费端的回执中记录 receipt['manifest_sha256']，完成构建后复核。
verify_mux_target(webp_target, sdk_build, sdk_profile, receipt)
```

`load_mux_target` 要求 `manifest.json` 明确记载布尔值 `with_mux=true`，
核对 SDK、源锁、工具、配方、探针及安装内容。返回值中的 `files` 使用相对
`prefix` 的路径。头文件集合按上游原始字节核对，库成员逐一校验 x86-64
目标架构，再用 SDK 的 `nm` 确认所需的公开函数。旧版三库安装保留在默认路径。

## 验证与分发

```sh
python3 -B tests/webkit_webp_mux_test.py
python3 -B tests/qt6_sdk_probe.py --image "$SYSTEM/xos-install.iso" \
  --payload "$WEBP_MUX_OUT/webp_mux.elf" --marker XOS_WEBP_MUX_PASS \
  --report "$GUEST/result.json"
```

客体探针在内存中无损编码带透明度的 2×2 RGBA 图像，加入 XMP 块，解复用后
核对元数据、尺寸及帧数，再解码并逐字节比较 RGBA。成功退出码为 0。
Skia 编码器与 WebCore 导出路径各自运行上层探针。

分发时保留 `prefix/share/licenses/libwebp` 中的 COPYING、PATENTS，
以及对应的锁定原档和 XOS 补丁。

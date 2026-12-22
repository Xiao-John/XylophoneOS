# 5781288c clarke webp mux target

2026-12-13，按 `STATE_L.md` 分工，在现有 WebP 1.6.0 目标上添加可选
静态 WebPMux 及 glibc 内存往返探针。默认解码配置继续选择原有三个库。

## 构建与消费边界

上游 `libwebp-1.6.0.tar.gz` 共 4,296,070 字节。逐项核对发行原档、源锁、
补丁、COPYING 和 PATENTS。上游 `CMakeLists.txt` 第 550–564 行用
`WEBP_BUILD_LIBWEBPMUX` 单独控制 `libwebpmux` 目标。
`src/mux/Makefile.am` 的实现为 `anim_encode.c`、`muxedit.c`、
`muxinternal.c` 和 `muxread.c`。这些文件沿用本次发行的 BSD 许可及附带专利声明。
两份原文随静态库安装到 `prefix/share/licenses/libwebp`。

[构建脚本](../../src/ports/webkit/webp/build_target.py) 默认保留 WebP、demux、
SharpYUV 三个页面依赖。加 `--with-mux` 时另装 `libwebpmux.a`、
`include/webp/mux.h` 并链接探针，`WEBP_BUILD_WEBPMUX` 始终关闭。
两种模式均核实配置生成的 `WEBP_USE_THREAD`，SDK 的 C/C++ 编译器、汇编器、
链接器、归档工具和 `nm` 按工具摘要绑定。

[消费端校验器](../../src/ports/webkit/webp/mux_target.py) 重新计算完整头文件集合的
规范摘要。基线是上游 `src/webp` 的 decode、demux、encode、mux_types 和 types
五个头及 `sharpyuv` 的两个公开头，复用版另含 mux 头。逐个检查依赖库成员的
x86-64 可重定位目标格式。开启复用时对四库检查共 29 个实际定义的函数，
其中 `WebPMuxNew` 与 `WebPAnimEncoderNew` 是内联入口，分别核对归档符号
`WebPNewInternal` 与 `WebPAnimEncoderNewInternal`。

`load_mux_target(target, sdk_build, sdk_profile)` 要求回执明确启用复用，
按本机 SDK、源锁、配方、工具、头文件、库、安装目录和探针重建回执。
消费者记录返回值中的 `manifest_sha256`，发布前调用
`verify_mux_target(target, sdk_build, sdk_profile, receipt)` 复核。
Skia 在后续栅格图中选择实际的编码单元，上层链接与图像导出另行验收。

## 宿主验证

```sh
python3 -B tests/webkit_webp_mux_test.py -v
```

2026-12-14，11 项[定向测试](../../tests/webkit_webp_mux_test.py)全部通过。
小型合成输入覆盖开关、源档、工具、旧回执、头文件和许可替换、SDK 变化、
依赖缺失、错误架构、缺函数、探针摘要及消费者二次读取。
各测试临时目录均已回收，清理前最大的文件物理分配量为 69,632 字节。
另用实际 SDK 的 `nm` 和现有默认安装复验三库符号，计算出的 21 项安装摘要
与旧回执完全一致。核对原档仅从 tar 流读取清单及必要成员。

| 输入 | SHA-256 |
|---|---|
| `libwebp-1.6.0.tar.gz` | `e4ab7009bf0629fd11982d4c2aa83964cf244cffba7347ecd39019a9e38c4564` |
| `webp/source_lock.json` | `7a536783248672469608012e493d7d264b11c8bbcb08a8cdf17bae58f13dea5e` |
| `webp/build_target.py` | `835fc7d5bb304aa7bb20b83f6887395e076b3d2374fdee5d5cffac29a8cdd948` |
| `webp/mux_target.py` | `21fcdce988452b46cd0063c4705a0ceadfb78f600e3fcadc27b63c5f61cad211` |
| `tests/fixtures/webkit/webp_mux.cpp` | `bb388240348ef0195e0555ec1e827f811988ba51de624c4fa620c994dda8e80b` |

## 目标与客体

```sh
python3 -B src/ports/webkit/webp/build_target.py --archive "$WEBP_ARCHIVE" \
  --sdk-build "$XOS_SDK_KIT/sdk" --sdk-profile "$XOS_SDK_KIT/profile.json" \
  --with-mux --jobs 2 --output "$WEBP_MUX_OUT"
python3 -B tests/qt6_sdk_probe.py --image "$SYSTEM/xos-install.iso" \
  --payload "$WEBP_MUX_OUT/webp_mux.elf" --marker XOS_WEBP_MUX_PASS \
  --report "$GUEST/result.json"
```

[探针](../../tests/fixtures/webkit/webp_mux.cpp) 核对编码、解码、复用及解复用四组
版本都为 1.6.0。无损编码 2×2 RGBA 样本，向 WebP 容器加入 XMP 块。
复用完成后先释放原图像编码，独立解复用结果并核对尺寸、单帧和 XMP 内容。
重新解码后逐字节核对全部 16 个颜色与透明度分量。验收要求客体打印
`XOS_WEBP_MUX_PASS`、正常退出 0 并回收资源。


## 实测

在 XOS 系统源 `182b02be`、GCC 16.2.0 与 QEMU 11.1.2 下完成上述命令。
WebP 目标图 184 步完成。静态 ELF 为 3,858,856 字节，成功标记出现一次，
退出码 0，回收 432 页。空闲页、任务和完成记录从 129,328、3、1 回到相同的值。
完成后用 `load_mux_target` 再次核对实际安装、SDK、编译器和 ELF。

| 对象 | SHA-256 |
|---|---|
| 系统 ISO | `dda8784e19436654487ba3317f9ea77f18ea7b7282eae25cd1cde454058d51b3` |
| SDK 配置 | `2ccbfb7064d77eefbb11b561afb934c164e276485773a4d316c6954a16290b9b` |
| WebP 清单 | `bdfaa421e7404dead991e54c55b1f77baf5718a5efa2901dfb106a6ab0e6e214` |
| libwebpmux.a | `fac947f8b34fd6d15a8ba1c3575af2990386bf7e005dee9e97183bbe838bbf89` |
| webp_mux.elf | `07438f620e4966466f4b11c2cd72c1505eafc1dead2e1f5d20949ae7c62e204b` |
| 客体回执 | `a1a04f4c8f66a38442ea72e91caa8d39cb9512a2778a4742948d85963decd1c6` |

# 39880034 · ClarkE 软件页面依赖与集成

首轮使用 2026-12-13 的 XOS 系统源 `182b02be94f6a08e26ec3641226e3186a272ca33`。
在一个稀疏检出中协调模块，将体积较大的构建输出和客体工作盘放在同一个
6 GiB 大小写敏感卷。主机为 macOS arm64，目标是 XOS x86-64 静态 glibc。
本组按模块记录独立的客体结果和生成图。复现命令使用变量表示工作目录，
实际摘要取自各次工具写出的原件。

## 系统与开发包

先从该提交导出系统、脚本、测试、配置与许可文件，在该源根运行
`python3 scripts/build.py --output-dir "$SYSTEM"`。以 GCC 16.2.0 签名源构建
C++ 运行时，按 [d1c1f2c8](d1c1f2c8_clarke_static_cxx_sdk_unwinder.md) 验证
libgcc 的成员替换，再由 `create_xypm_profile.py` 验证 glibc C/C++ 配置。
客体均用 QEMU 11.1.2。系统构建 ID 为 `a2b810c1fff9b36c`。

| 对象 | SHA-256 |
| --- | --- |
| 系统清单 | `8d33b7c23cac921da750070052655f45f29e7445042d6c32413a14980165dbbe` |
| 启动 ISO | `dda8784e19436654487ba3317f9ea77f18ea7b7282eae25cd1cde454058d51b3` |
| C/C++ SDK 清单 | `fb3abc452ccf54f7ec0c0d4b0a247fde17c2614f1f6634e5b0c73cd9c718f29a` |
| SDK 配置 | `2ccbfb7064d77eefbb11b561afb934c164e276485773a4d316c6954a16290b9b` |
| SDK 树 | `b7085d6ae6f563bf38c5145746030fb4d2463b15f9af13569a5de1abee3c904d` |

## 逐层结果

| 模块 | 实际边界 | 证据 |
| --- | --- | --- |
| 页面所有者 | 1 MiB 线程启动、4 次退出回收，返回 0 | [c24be942](c24be942_clarke_page_owner.md) |
| ICU 79.1、FreeType、HarfBuzz | xsh、dash 均得到字形 5042 和 13×18 位图，墨迹 124 像素，缺失字体如期拒绝 | [173c5dd3](173c5dd3_clarke_font_stack_current_icu.md) |
| LibXml2、Fontconfig 和软件 Skia | XML 正反例、12×10 栅格、FAT 文件流、字体别名与空目录、通过 Skia 选择和绘制字形 | [c139c5f5](c139c5f5_clarke_webcore_target_inputs.md) |
| SQLite 3.54.1 | 并发内存数据库、互斥与提交回滚，磁盘 VFS 另验 | [012f8e53](012f8e53_clarke_software_sqlite_target.md) |
| OpenSSL 3.5.9 | SHA-256、随机数、TLS 1.3 P-256 校验交换、拒绝错误主机名、拒绝缺少熵源以及进程回收 | 下方构建与客体命令 |
| WebP 1.6.0 | XOS 的 libwebp、demux 和 SharpYUV 静态归档与安装头检查 | 下方构建命令 |

使用同一份系统和 SDK，所有带资源对照的上述客体验收均通过。
OpenSSL 在独立进程内验证受控交换。公开网络、站点证书链和浏览器加载另验。

```sh
python3 src/ports/webkit/webp/build_target.py --archive "$WEBP_ARCHIVE" \
  --sdk-build "$KIT/sdk" --sdk-profile "$KIT/profile.json" --output "$WEBP_OUT" --jobs 4
python3 scripts/build_openssl_target.py --archive "$SSL_ARCHIVE" --signature "$SSL_SIGNATURE" \
  --release-keys "$SSL_KEYS" --sdk "$KIT/sdk" --profile "$KIT/profile.json" \
  --output "$OPENSSL_OUT" --jobs 4
python3 tests/openssl_target_guest.py --build "$OPENSSL_OUT" --sdk "$KIT/sdk" \
  --profile "$KIT/profile.json" --system "$SYSTEM" --system-source "$SYSTEM_SOURCE" \
  --output "$SSL_GUEST"
```

| 对象 | SHA-256 |
| --- | --- |
| WebP 安装清单 | `3db62b00d913427fa2acc07856a12cd52603968f5f03d2f060743e903a0ef293` |
| OpenSSL 构建回执 | `c4eac5867aab9f5fbb6365489f0e7a39d9c5c0e4ee431906d0458179caf547f2` |
| OpenSSL 客体回执 | `4f46ef5b77c51a5be0445ed1d0f629cee34ac374ebb75c4e82d6b007af78ac9d` |

## 2026-12-22 软件图收尾

前文的系统、SDK 与客体摘要取自 12 月 13 日的历史运行。此次复核从
`22301a26`、`639c898a`、`5b3b2cf8` 的无冲突合并树开始，14 个组件的接入见
[2c14f58b](2c14f58b_clarke_scoped_component_probes.md)，静态编码器见
[f59aab92](f59aab92_clarke_software_skia_encoders.md)。

`configure_software.py` 按实际栅格归档、字体后端及 WebP 回执识别编码器。
默认 18 库，完整 JPEG、PNG、WebP 编码配置再使用 `libwebpmux.a`。
软件源锁和模式进入缓存标识。验证缓存、生成头和编译器实际预处理的宏后，
归档记录绑定配置器、编译图及依赖库。组件和整页链接复核选用的库，
客体准入再比较链接清单。原有历史归档保持默认模式。

在 macOS arm64 使用 Python 3.12.15、CMake 4.4.4、Ninja 1.13.2、
x86_64-elf-g++ 16.2.0 和 GNU patch 2.8.1。运行
`python3 -B -m unittest discover -s tests -p 'webkit_*test.py'` 通过 94 项。
包括两个模式的小型 CMake 图、实际 GNU 编译和归档、错配宏、缺失 mux、
库摘要变化、配置身份、组件链接顺序和客体启动前拒绝。
软件源锁 SHA-256 为 `b47ca45c5216af6a01c5bd694a50461c2ce0ac04c8ae8f4d506c2f6d5e8f4459`。
按锁顺序重算基础与软件补丁共 48 份、WTF 平台源 3 份，摘要相符。
从新建的 `Source/WebCore/PlatformJSCOnly.cmake` 开始，在空目录依次提取并执行
20 份涉及该文件的补丁段，`gpatch --batch --fuzz=0 -N -p1` 全部通过且无偏移。

旧 WPE 2.54.2 源包和构建卷在此次现场不可用。此次没有执行完整源包重放、
目标 Skia 和 WebCore 全量构建、整页链接、XOS 客体或 Qt 视口验收。
下一步按[页面构建说明](../../src/ports/webkit/page/README.md)重新准备锁定源包，
使用同版 SDK 和带 mux 的栅格及字体后端配置新目录，先执行编码器探针和
各组件编译，再按同图完成归档、链接以及客体测试。

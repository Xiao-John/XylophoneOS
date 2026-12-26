# 5b23308f · ClarkE 软件 WebCore 交叉配置

2026-12-13。并行工作基线 `182b02be`。本组新增
`src/ports/webkit/page/configure_software.py`、`tests/webkit_software_configure_test.py`
和本记录。向[静态归档记录器](fb99e605_clarke_webcore_archive_receipt.md)提供可重跑的
CMake Ninja 图，沿用既有用户态 ABI 和静态 glibc C/C++ kit。

## 配置和交接

将锁定的 WPE 源码和构建目录放在大小写敏感卷。依赖的 target 参数指各自
`manifest.json` 所在的构建目录。OpenSSL 取 `scripts/build_openssl_target.py`
的安装目录及上层 `report.json`，SQLite 取 `src/ports/webkit/sqlite/build_target.py`
的安装目录及上层清单。原生头目录合并同一系统源的 `src/shared/include/xos` 与
`src/user/include/xos` 下的 `.h`、`.hpp`。真实 GCC 16.2.0 预处理七个直接引用的
原生头时，只有 C++ 头的输入在 `process_abi.hpp` 第 5 行找不到 `xos/pipe_capacity.h`。
补齐共享 C 头后预处理退出 0，配置回执也记录两种头的摘要。

```sh
python3 -B src/ports/webkit/page/configure_software.py \
  --prepared "$PREPARED" --sdk-kit "$KIT" --build "$BUILD" \
  --icu-target "$ICU" --xml-target "$XML" --font-target "$FONTS" \
  --fontconfig-target "$FONTCONFIG" --webp-target "$WEBP" \
  --raster-target "$RASTER" --font-backend "$FONT_BACKEND" \
  --openssl-prefix "$OPENSSL/prefix/usr" --sqlite-prefix "$SQLITE/prefix" \
  --native-include "$NATIVE"
. "$BUILD/xos/environment.sh"
python3 -B src/ports/webkit/page/record_archive.py --prepared "$PREPARED" \
  --sdk-kit "$KIT" --build "$BUILD" --output "$ARCHIVE" --incremental --jobs 1
```

- 校验准备清单、源锁、补丁、平台文件、ICU 和各生产者对 SDK 的绑定，核对 18 个
  静态库的摘要和 x86-64 ELF 成员。复核字体、XML、WebP、SQLite 和 OpenSSL 的
  安装头集合。单独记录栅格库清单未覆盖的编解码头。
- 宿主编译 `unifdef`，目标编译沿用 `icu/xos-compiler`。限制 CMake 目标库、头和包
  搜索根，隔离宿主 pkg-config。使用 JSCOnly、静态 JSC 和软件 Skia，关闭 JIT、
  WebAssembly、采样、WebGL、WebGPU、视频和 Web Audio。
- 沿用[历史静态归档](../reports/clarke_webcore_full_archive_20261127/archive.json)
  的默认 Release C++ 参数及普通源合并成本上限 2。上游 JSBindings 的独立上限为 64。
  可传 `--optimize-size` 将 C++ 的 `-O0` 切换到 `-Os`，同时去掉
  `RELEASE_WITHOUT_OPTIMIZATIONS`，核对 WebCore 实际编译行并记录缓存参数。
  默认 thin archive 和无预编译头，
  降低构建目录占用。可用 `--no-thin` 选择普通归档。复用已有目录时核对来源和 kit。
- `$BUILD/xos/configure.json` 区分预检、CMake、生成图验证和配置成功。运行日志每份
  最多保留 4 MiB。成功后生成 `environment.sh` 和逐行列出链接器 `--archive` 输入的
  `dependencies.txt`。配置阶段只读取 Ninja 图的对象列表，构建与验收由下一条命令负责。

## 已执行的检查

macOS arm64，Python 3.12.15、Apple clang 21.0.0、CMake 4.4.4、Ninja 1.13.2、
x86_64-elf GCC 16.2.0 和 GNU ar 2.47.20260726。

```sh
python3 -B -W error tests/webkit_software_configure_test.py -v
python3 -B -W error tests/webkit_archive_receipt_test.py -v
python3 -B -W error tests/webkit_local_page_link_test.py -v
```

依次通过 6、6、9 项。小型测试实际运行 C/C++ 交叉驱动、CMake、Ninja 和 GNU ar，
验证重复配置、thin 切换普通归档、环境引用、生成头与缓存冲突、依赖混用、头文件
变更和缺失输入。输入及输出位于自动清除的临时目录。

另读取 `software_lock_sha256=8b71333f…` 的准备清单 `4f49a737…`，源锁验证通过。
用该版本的 `Source/ThirdParty/unifdef/unifdef.c` 执行 `cc -std=gnu99 -O2` 和
`unifdef -h`，均退出 0。核对真实 SQLite 的 SDK 清单、profile、`verify_profile`
绑定、安装头及库，`libsqlite3.a` 为 2,048,950 字节，一个 x86-64 ELF 成员，
SHA-256 为 `6d68106d21d0508e0b143142b995b8a010ef8d702a4460aab04cd3b0dd1d896b`。

在临时目录用 `cmake -P` 加载该 WPE 的 `WebKitFeatures.cmake` 与
`OptionsJSCOnly.cmake` 选项段，执行 `CREATE_CONFIGURATION_HEADER()`，
逐项核对配置器要求的 `ENABLE_*` 和 `USE_*`，全部相符。另用小型 Ninja 配置加载
同版 `FindHarfBuzz.cmake`、`FindWebP.cmake`，在无宿主 pkg-config 时找到了指定的
小型示例库和真实 SQLite 3.54.1。CMake 提示 XOS 缺少平台模块，配置退出 0。

## 真实 WPE 图

以 `--optimize-size` 和上述 9 项构建输入运行配置器。初次验证在 Fontconfig 内
遇到嵌套归档，[重建后](c139c5f5_clarke_webcore_target_inputs.md) 18 个依赖库的
2384 个 ELF 成员均通过。CMake 随后报告缺少 `LibXslt::LibXslt` 与
`LCMS2::LCMS2`。这套 18 库没有 XSLT、LCMS2 和 WOFF2 解码器。显式关闭对应选项，
逐项核对缓存和生成的 `cmakeconfig.h`。CMake 仍提示未知 XOS 平台，交叉编译
配置、Ninja 生成和图检查退出 0。记录了 74 个原生 C/C++ 头。

| 输入或输出 | SHA-256 |
| --- | --- |
| SDK 树 | `b7085d6ae6f563bf38c5145746030fb4d2463b15f9af13569a5de1abee3c904d` |
| 软件源锁 | `b608fb1d398b55556744ddbeabc7d3239ee2e3f8a21579362e6413da7869b8e3` |
| 准备清单 | `c74788e3595a86beaaa269f01f97cb21d5909f81ffdd241d41a371f3aae897c3` |
| CMake 缓存 | `073a1aba9509ffbdd28d7b1e67cf13dc02294641a41340053c2973c8d395b774` |
| 编译数据库 | `559d5dcbbb47ee83b9f6e6de6ba8203b3f9fd74298c05655392adbf64cac5661` |
| Ninja 图 | `6f4f5ea5c76f110a838da0b677ed4b9fc7364b8388192787ec836e195303fbfe` |
| 生成配置头 | `96af6b0fd860509ed8f691b229c775d66518134b77d872d150d023b85275aef9` |
| 配置回执 | `0e67f92aec082b7c49a33c89546e0735a76dfa93f5258b5d29aba1cdd59c989e` |

实测取自集成中的软件图，包含对主题、ICU、网络句柄、键值、系统字体、PAL、
键盘、资源类型及屏幕属性的九个补丁，回执状态为 `software_webcore_configured`。
图中 WebCore 2221、PAL 15、JavaScriptCore 649、WTF 173、bmalloc 168 个目标对象。
编译、链接与客体各有独立验收。

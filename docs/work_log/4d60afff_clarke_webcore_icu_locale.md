# 4d60afff clarke webcore icu locale

2026-12-13。ClarkE runtime 线在 WPE WebKit 2.54.2 的软件版 WebCore 源表中接入
[ICU 地域实现](../../src/ports/webkit/page/icu_locale.patch)。补丁 SHA-256 为
`d766d837d6e057de9859a6421791163d33aab48ab314cb1f45d37c35ff514246`。

## 源表和依赖

`Document::getCachedLocale` 在首次缓存指定语言时调用 `Locale::create`，
`PlatformLocale.h` 的 `Locale::createDefault` 通过同一入口传入默认语言。
原软件图已从 `Sources.txt` 引入 `PlatformLocale.cpp`、`LocaleToScriptMapping.cpp`
和 `LocalizedStrings.cpp`，缺少创建具体地域对象的实现。

对照 `SourcesWPE.txt`、`SourcesGTK.txt` 和 `PlatformHaiku.cmake`，在
`PlatformJSCOnly.cmake` 的 `XOS_WEBCORE_SOFTWARE` 分支中追加上游
`platform/text/LocaleICU.cpp`。该文件实现 `Locale::create` 并返回 `LocaleICU`。

- 上游使用 `udat` 和 `udatpg` 读取日期、时间格式，数字处理受
  `!UCONFIG_NO_FORMATTING` 保护。现有 ICU 构建脚本保留格式化功能。
  `OptionsJSCOnly.cmake` 要求 ICU 的 data、i18n 和 uc，WTF 链接三个组件，
  WebCore 已包括 WTF 及 `ICU::uc`。
- `USE(HARFBUZZ)` 分支把书写系统映射为 HarfBuzz 脚本并读取横向书写方向。
  软件图已有 `USE_HARFBUZZ=1` 和 `HarfBuzz::HarfBuzz`、`HarfBuzz::ICU`。
  [字体构建器](../../src/ports/webkit/fonts/build_target.py)单独编译 `hb-icu.cc`。
  [本地页链接器](../../src/ports/webkit/page/link_local_page.py)已要求上述五个目标归档。

## 定向检查

以已重放至 `custom_function_registry_include.patch` 的锁定源码为输入，
复制相关 CMake 文件到临时目录。GNU patch 2.8.1 顺序应用主题与地域补丁，
逆序还原。全部操作零偏移、零 fuzz，回滚地域补丁后与主题版逐字节一致，
继续回滚主题后与锁定输入逐字节一致。

```sh
page=src/ports/webkit/page
gpatch --batch --fuzz=0 -N -p1 -d "$COPY" < "$page/software_theme.patch"
gpatch --batch --fuzz=0 -N -p1 -d "$COPY" < "$page/icu_locale.patch"
gpatch --batch --fuzz=0 -R -p1 -d "$COPY" < "$page/icu_locale.patch"
gpatch --batch --fuzz=0 -R -p1 -d "$COPY" < "$page/software_theme.patch"
```

在两份补丁均已应用时，用 CMake 4.4.4 的 `-P` 模式执行临时脚本，读取
WebCore 与 WTF 的库列表、平台宏与源表片段，并展开平台 include 和统一源表。

| 软件图 | 统一源表 | 地域工厂源文件 |
|---|---|---|
| 开 | `Sources.txt`、`platform/SourcesAdwaita.txt`、`platform/SourcesXOSSkia.txt` | 独立编译的 `LocaleICU.cpp` 恰好一次 |
| 关 | `Sources.txt` | 平台分支未加入地域实现 |

临时副本已回收。以上验证覆盖源表选择和依赖声明。主代理负责软件源锁、
完整配置及目标编译。客体仍需验证地域对象创建、数字和日期格式以及文字方向。

软件锁按软件主题、地域实现的顺序重放，地域实现无偏移、零 fuzz。本步锁摘要为
`5fa85a4131cc409d30364dffe676f05347955cc58e12ea29eb47e8054acd0d02`。

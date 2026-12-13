# 76a3a8d5 clarke software system fonts

2026-12-13，基线 `bb8caaae`。ClarkE runtime 线为 WPE WebKit 2.54.2 的软件版
WebCore 接入[系统字体数据库](../../src/ports/webkit/page/software_system_fonts.patch)
和[状态切换探针](../../tests/fixtures/webkit/system_fonts.cpp)。

## 源表和动态失效

通用 `Sources.txt` 已有 `SystemFontDatabase.cpp` 的九种 CSS 字体缩写缓存，
缺少平台数据库入口。沿用 WPE 和 GTK 的 `SystemFontDatabaseGLib.cpp` 以及
`platform/glib/SystemSettings.cpp`。两者直接使用 WebCore、WTF 和已启用的
Skia 类型。只在 `XOS_WEBCORE_SOFTWARE` 下选择这两个单元、设置头和头文件
搜索目录。平台检查沿用 `OS(XOS)`，构建图无需 GLib、GTK 或 WPE 平台库。

- 上游以 `fontName` 是否有值判断本次变更是否覆盖整组字体属性。
  XOS 在更新族名、字号和字重之后立即调用 `SystemFontDatabase::invalidate`，
  使设置观察者读取新值。空字体描述配合空属性恢复默认缩写。
- Skia 的 `-webkit-system-font`、`-webkit-system-ui`、`system-font`、
  `system-ui` 和 `ui-sans-serif` 共用 `defaultSystemFont`。XOS 优先使用
  明确的族名，避免把描述中的 `Bold`、`Medium` 等字重当作族名。
  没有明确族名时沿用上游从字体描述取名和默认 `Sans` 的逻辑。
- `FontCache::cachedFontPlatformData` 按传入的族名缓存查询结果，实际匹配发生在
  Skia 的 `createFontPlatformData`。因此在首次字体查询时，通过已有的
  `std::call_once` 入口 `FontCache::platformInit` 注册进程生命周期的设置观察者。
  字体组更新时调用 `FontCache::invalidateAllFontCaches`，清除主线程和工作线程的
  平台数据与级联缓存。回调只持有静态入口，避免捕获某个线程的字体缓存实例。

## 定向验证

在已经应用至 `icu_locale.patch` 和离线资源调整的锁定源码局部副本上运行。
`$COPY` 目录只需涉及补丁与定向检查的文件。

```sh
page=src/ports/webkit/page
gpatch --batch --fuzz=0 -N -p1 -d "$COPY" < "$page/generic_keyed_coding.patch"
gpatch --batch --fuzz=0 -N -p1 -d "$COPY" < "$page/software_system_fonts.patch"
gpatch --batch --fuzz=0 -R -p1 -d "$COPY" < "$page/software_system_fonts.patch"
gpatch --batch --fuzz=0 -R -p1 -d "$COPY" < "$page/generic_keyed_coding.patch"
```

GNU patch 2.8.1 正反应用均为零偏移、零 fuzz。撤销系统字体补丁后与通用编码图
逐字节一致，继续撤销通用编码补丁后与输入逐字节一致。中间使用 CMake 4.4.4
的 `-P` 模式展开真实平台源表片段及其 include。

| 软件图 | 核对结果 |
|---|---|
| 开 | 通用数据库、平台数据库、系统设置、Skia 字体缓存各一次，保留 ICU 与两个通用编码单元及所需私有头 |
| 关 | 通用源表保留，未选入软件分支的源文件、设置头与搜索目录 |

已运行上游 `dom/make_names.pl --fonts`，确认生成 `WebKitFontFamilyNames.h`
及对应 C++ 文件，导出初始化入口与所需字体名。副本和生成物共 52,757 字节，
临时目录已回收。

| 输入 | SHA-256 |
|---|---|
| `generic_keyed_coding.patch` | `95cb8798136638f133197409f510e5604ad9be4de43b0cc9252bbe6afc1cfd79` |
| `software_system_fonts.patch` | `681bcb6eeaa91faee536138b39b99e7c78f20afe6b8ecab5c130426c759bc14f` |
| `system_fonts.cpp` | `03a8c8021e3a95ef3441bb806b9caff44422d00c367e622c61f0513aff9fc69a` |

## 后续客体验收

探针在页面所有者线程初始化 JSC、WTF 和字体名，预填九种系统字体缩写。更新后
检查观察者读取的属性、局部设置保持原值、含小数字号的第二次切换、默认值恢复和
观察者注销。每个阶段同时检查 Skia 使用的系统族名。成功标记为
`XOS_WEBCORE_SYSTEM_FONTS_PASS`。这里的族名是设置输入，实际字体文件匹配、
Skia 缓存刷新和像素输出需要独立运行验证。主代理负责更新软件源锁并实编。

从 WPE 2.54.2 锁定归档运行 `page/prepare_source.py --patch gpatch`，
包含通用键值编解码和系统字体的全部补丁严格重放通过。
软件源锁摘要为 `5b8f32bfa62ddebe0d311a9af8c62c8a9249fa1cce1e4ea1c606ec33a0457da0`，
准备清单摘要为 `7211fba456f065ea59f20ceb1c3e57600336b52f60f684de33ce81716d0e7e24`。

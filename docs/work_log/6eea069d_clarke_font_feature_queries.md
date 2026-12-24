# 6eea069d · ClarkE WebCore 字体能力查询

2026-12-13。负责 `src/ports/webkit/page/font_features.patch`、
`tests/fixtures/webkit/font_features.cpp` 和本工作记录。按锁定的 XOS 软件图与
字体库构建选项约束 CSS 字体技术和格式查询。

## 调用链与调整

WPE WebKit 2.54.2 的 `CSSSupportsParser.cpp` 用
`FontCustomPlatformData::supportsFormat` 和 `supportsTechnology` 处理
`@supports`。同一对接口也决定 `CSSFontFaceSrcValue.cpp` 何时跳过不受支持的
字体候选。Skia 上游的技术查询调用 `notImplemented()` 后一律返回真。

补丁只在 `FontCustomPlatformDataSkia.cpp` 的 XOS 分支改变结果。按准备树、
实际编译行和目标库核对如下。

| 查询 | 当前结果 | 依据 |
| --- | --- | --- |
| truetype、opentype、collection | 支持 | Skia 读取字体数据并按 `ttcf` 集合成员的家族名选取，Fontconfig 后端传递字体索引 |
| woff、svg | 支持 | `CachedFont` 的 WOFF1 解包与 `CachedSVGFont` 的独立 SVG 字体转 OpenType 路径 |
| woff2、embedded-opentype、旧式 variations 格式 | 不支持 | `USE_WOFF2=0`、`ENABLE_VARIATION_FONTS=0`，缺少 EOT 解码路径 |
| features-opentype、features-aat | 支持 | `USE_HARFBUZZ=1`，`FontCacheSkia` 收集特性，`ComplexTextControllerSkia` 传入 `hb_shape`，目标库含 OpenType 和 AAT 布局实现 |
| color-COLRv0、color-COLRv1 | 支持 | FreeType 2.13.3 启用 `TT_CONFIG_OPTION_COLOR_LAYERS` 和 `TT_SUPPORT_COLRV1`，Skia 字形绘制实现已选入 |
| color-CBDT、color-sbix、color-SVG | 不支持 | 目标 FreeType 未启用内嵌 PNG 解码。FreeType 能提取 SVG 文档，XOS Skia 尚无 OpenType SVG 字形解码器 |
| palettes、variations、features-graphite、incremental、无效枚举 | 不支持 | Skia 字体后端尚未接入 CSS 调色板选择，WebCore 变轴开关关闭，未接 Graphite 和增量字体传输 |

## 验证与交接

2026-12-13 至 14 日在 macOS arm64 核对配置回执中软件锁为
`b608fb1d…` 的现图。GNU patch 2.8.1 在上游单文件副本上以
`--batch --fuzz=0 -N -p1` 应用成功。独立临时目录核对时占用 12 KiB，已清除。
`x86_64-elf-nm` 实查目标 HarfBuzz 的 `hb_aat_layout_position`、
`hb_aat_layout_substitute`、`hb_ot_shape_plan_t::substitute`、`hb_shape`，
FreeType 的 `FT_Get_Color_Glyph_Layer`、`FT_Get_Color_Glyph_Paint` 和
Skia 的 `drawCOLRv0Glyph`、`drawCOLRv1Glyph` 定义。

按源树枚举核对补丁的全部 12 个分支。夹具包含 23 个 CSS 条件，
覆盖 7 个格式、11 个有效技术名称、未知值、多值和组合条件，另查无效枚举以及
五个不支持的格式提示。已静态核对 `CSSValueKeywords.cpp` 生成结果、
`StyleKeyword+Mappings.h` 的枚举映射和夹具拼写。夹具预期输出
`XOS_WEBCORE_FONT_FEATURES_PASS`。

- 补丁 SHA-256 为 `71dc15713c669faf7a40ad15bcba7dc263fb4628a65db67c70d20ed312cab6cd`。
- 夹具 SHA-256 为 `cfafcab4e3e4eba389ae19a38d4efe094af1fa3a7709a73a151d08863b7f151b`。

主代理负责源锁、组件清单和编译。当前图的字体平台实现位于
`UnifiedSource-platform-227.cpp.obj`，CSS 条件和字体候选入口分别在
`UnifiedSource-css-126.cpp.obj` 和 `UnifiedSource-css-18.cpp.obj`。
本轮结论仅覆盖构建能力及静态接线。XOS 组件运行、具体字体文件的加载、
集合成员选择、AAT 字形结果和 COLR 像素仍需分别实测。

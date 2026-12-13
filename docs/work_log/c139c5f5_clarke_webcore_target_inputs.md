# c139c5f5 · ClarkE 同一套 SDK 上的 XML 和软件栅格

2026-12-13，接续 [173c5dd3 的 ICU 构建](173c5dd3_clarke_font_stack_current_icu.md)。
WebCore 原软件图要求固定的 ICU 离线包及其 SDK 树，栅格构建还固定一份字体清单。
新的 [目标输入检查](../../src/ports/webkit/target_inputs.py) 接受显式指定的、由同一
glibc SDK 和配置实际编译的 ICU，保留省略该选项时的历史摘要检查。

- [LibXml2](../../src/ports/webkit/libxml2/README.md) 和 [Skia](../../src/ports/webkit/raster/README.md)
  统一使用 `--icu-target "$ICU_OUT"`，开始及发布清单前核对安装、依赖和 SDK。
- 栅格构建按字体回执核对构建器、夹具、驱动、交叉工具、源锁、QtBase 归档和 ICU。
  单独遍历 FreeType 头树，核对原有验收清单的全部 108 个条目，逐成员验证
  `libfreetype.a` 为 ELF64 x86-64 可重定位对象，再核对字体清单摘要。
- 两个构建器显式选择 XOS 的汇编器和链接器，分别覆盖编译器子程序及 PATH 查找。

## 实测

`python3 -B -W error tests/webkit_target_inputs_test.py -q` 五项通过。
宿主回归覆盖重开 ICU、历史约束、字体输入漂移、额外或链接头和不同目标的对象，
实际调用消费方检查函数。另将 QtBase 6.8.3 源档对应头文件逐件解出并计算摘要，
108 项与历史头树完全相同。

```sh
python3 src/ports/webkit/libxml2/build_target.py --archive "$LIBXML2_ARCHIVE" \
  --sdk-build "$KIT/sdk" --sdk-profile "$KIT/profile.json" \
  --icu-target "$ICU_OUT" --output "$XML_OUT" --jobs 4
python3 tests/webkit_xml_guest.py --system "$SYSTEM" --target "$XML_OUT" --output "$XML_GUEST"
```

使用 XOS `182b02be` 系统与 GCC 16.2.0，QEMU 11.1.2 客体的 SAX2 push
正例退出 0，错误结束标签退出 2。两次运行前后资源均为 `[129328, 3, 1]`。
CMake 发现 2.15.4，重复的同目录可用，其他目录被拒绝。结果 `passed_subset`。

| 对象 | SHA-256 |
| --- | --- |
| 系统 ISO | `dda8784e19436654487ba3317f9ea77f18ea7b7282eae25cd1cde454058d51b3` |
| SDK 清单 | `fb3abc452ccf54f7ec0c0d4b0a247fde17c2614f1f6634e5b0c73cd9c718f29a` |
| 配置 | `2ccbfb7064d77eefbb11b561afb934c164e276485773a4d316c6954a16290b9b` |
| ICU 构建 | `1fb2d1fcbed663a29e832335ca70a70361cbcb48cdc92973fabb55368395dced` |
| 字体构建 | `cfb6413994444956e47f7a4dee0f785be72a0fab96af8a825a75fb40bd32f3db` |
| LibXml2 构建 | `07d357e6ca03314dcfbaa601c4e90d136380e3466288984ce31175cbca5ef48f` |
| XML 探针 | `4e1d3dfcd7d87befec371be12ead382ed14cdf75196d1a78663165ddab9cd581` |

## Fontconfig 构建

Fontconfig 2.16.0 源档中的 `config.guess` 使用 `#!/usr/bin/sh`。
macOS 上文件存在，直接调用仍返回 `ENOENT`。改由 PATH 中的 `sh` 显式解释，
重新从锁定归档解包、配置、交叉编译和链接通过。此处沿用同一个 SDK，
从上述字体和 LibXml2 前缀读取输入。目标清单 SHA-256 为
`73f7d58dcc438a612afa09c4d82878e0baf9dba911da925bdf894edb451d3468`。

```sh
python3 src/ports/webkit/fontconfig/build_target.py --archive "$FONTCONFIG_ARCHIVE" \
  --sdk-build "$KIT/sdk" --font-target "$FONTS_OUT" --xml-target "$XML_OUT" \
  --output "$FONTCONFIG_OUT" --jobs 4
```

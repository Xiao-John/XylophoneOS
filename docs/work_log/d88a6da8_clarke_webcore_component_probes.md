# d88a6da8 · ClarkE WebCore 组件目标

2026-12-13。负责 `src/ports/webkit/page/link_local_page.py` 的公共编译链接逻辑、
`src/ports/webkit/page/link_component.py`、`tests/webkit_component_link_test.py` 与
本工作记录。用同一 XOS SDK 与 WebCore 目标图分别生成键值编解码、系统字体、
离线页面策略、PAL 服务、键盘、资源类型和屏幕夹具的诊断回执和可执行目标。

## 构建接口

整页链接器基于 `413736bf`。抽出源图绑定、编译器和静态链接过程，保留整页入口对
完整归档、`local_page.cpp`、`TestPage.cpp`、页面所有者、离线策略和 HTML 的校验。
组件入口只接受下表七项。每个组件都绑定同名的仓库夹具和 `threading/page_owner.hpp`。

| 参数 | 软件图补丁 | 额外绑定 |
| --- | --- | --- |
| `keyed_coding` | `generic_keyed_coding.patch` | 通用编解码器和 IndexedDB 键路径实现 |
| `system_fonts` | `software_system_fonts.patch` | 系统设置、字体数据库和 Skia 字体缓存 |
| `offline_page_strategy` | `offline_resource_handle.patch` | 资源句柄、离线策略头和单独编译的 `TestPage.cpp` |
| `keyboard_events` | `keyboard_events.patch` | 键盘事件、修饰键状态与文本分流 |
| `mime_registry` | `mime_registry.patch` | 内建资源类型表和文件名推导 |
| `screen_properties` | `screen_properties.patch` | 显示快照、矩形、工作区和软件色彩 |
| `pal_services` | `upstream_pal_services.patch` | 通用时钟、声音入口和编辑缓冲区的实现与头 |

先按[软件配置](5b23308f_clarke_software_webcore_configure.md)生成 CMake Ninja 图。
生成相应头文件后，可先检查一个组件的编译。示例取 `keyed_coding`，各次运行使用
独立空输出路径。

```sh
component=keyed_coding
python3 -B src/ports/webkit/page/link_component.py --component "$component" \
  --prepared "$PREPARED" --build "$BUILD" --sdk-kit "$KIT" \
  --compile-only --output "$CHECK/$component"
```

`--compile-only` 校验 `$BUILD/xos/configure.json`、准备清单、软件锁、生成头、缓存、
Ninja 图、编译数据库和 SDK。用 WebCore 目标参数实际编译夹具，核对 x86-64 对象
和编译器依赖文件，退出时回收临时对象。缺少生成头时在 `<component>.cpp.log`
查看真实报错。成功时 `<component>_compile.json` 只记录 `compiled_only`。

取得[五库回执](fb99e605_clarke_webcore_archive_receipt.md)后，执行组件静态链接。

```sh
python3 -B src/ports/webkit/page/link_component.py --component "$component" \
  --prepared "$PREPARED" --build "$BUILD" --sdk-kit "$KIT" \
  --archive-receipt "$ARCHIVE/archive.json" --output "$TARGET/$component"
```

链接前核对归档成功状态和五库、SDK、生成图与配置记录的一致性。按
`$BUILD/xos/dependencies.txt` 读取 18 个已记录的库，逐一检查实际内容与目标架构。
复用整页的 GNU ld 参数、归档分组、未解析符号记录和 ELF 验证。输出为
`<component>.elf` 和 `<component>_link.json`。成功状态为 `component_linked`，
`guest` 和 `local_page` 各自保持 `not_run`。`component_sources` 绑定链接时的对应
源码，组件行为由独立客体测试验证。

## 已执行的检查

macOS arm64、Python 3.12.15、GNU x86_64-elf GCC 16.2.0 和 GNU binutils
2.47.20260726，回归配置使用 CMake 4.4.4 与 Ninja 1.13.2。

```sh
python3 -B -W error tests/webkit_component_link_test.py -v
python3 -B -W error tests/webkit_local_page_link_test.py
python3 -B -W error tests/webkit_local_page_receipt_test.py
python3 -B -W error tests/webkit_archive_receipt_test.py
python3 -B -W error tests/webkit_software_configure_test.py
```

依次通过 7、9、3、6、6 项。组件测试在临时目录使用小型独立翻译单元和测试用 SDK
输入，实际调用 XOS 编译器包装器和 GNU 工具，生成静态 x86-64 ELF，再验证整页客体
入口会拒绝组件回执。反例覆盖任意名称、混合模式、配置变更、依赖替换、缺少生成头
和链接缺符号。临时产物随测试回收。

只读检查实际 WPE 2.54.2 准备树，运行 `configure_software.prepared_source`，
接续四次 `link_component.bind_component` 和 `input_set.recheck`。准备清单 SHA-256
为 `4fbcb657f69d3be6feb4c993db773587a785165accb2eda727cd44c71d6fabf4`，
软件锁为 `ee50aad7b0ffb77f5caeb100f75cf6397183c8817c7965702ce5f4d2cf95485e`。
共复核 69 个输入文件，含四组组件的 12 条专有源码。旧准备树的锁为 `5b8f32bf…`，
已由含 PAL 补丁的新准备树接替。

追加键盘事件、MIME 注册表和屏幕属性后，从原档重新应用 40 个补丁。软件源锁
`b608fb1d398b55556744ddbeabc7d3239ee2e3f8a21579362e6413da7869b8e3`，
准备清单 `c74788e3595a86beaaa269f01f97cb21d5909f81ffdd241d41a371f3aae897c3`。
七次 `bind_component` 与统一复核覆盖 85 个输入，含 22 条专有源码。
组件链接器、整页链接器与启动前检查在扩展后通过 7、9、3 项。

## 目标编译

在上述准备树和同一份 18 个目标库上，使用
`configure_software.py --optimize-size`、[生成头和绑定步骤](../../src/ports/webkit/page/README.md)
以及上文的 `--compile-only` 命令逐一编译。GCC 16.2.0 读到的全部输入文件在
发布诊断前再次核对。配置清单为
`0e67f92aec082b7c49a33c89546e0735a76dfa93f5258b5d29aba1cdd59c989e`。
首次运行离线夹具因旧版 Vector 接口失败，见
[修复和复跑](52208d5f_clarke_offline_page_strategy.md)。
复跑后七组均为 `compiled_only`，临时目标随测试回收。实际静态链接与客体另验。

| 编译单元 | 依赖计数 | x86-64 目标对象 SHA-256 |
| --- | --- | --- |
| keyboard_events.cpp | 528 | `96ca0f98ccaa3936a3a9af0b2bf2f06bd443736ed6ed1e45eec211e24fc23418` |
| keyed_coding.cpp | 506 | `2f7c5b8d49689d20fc3ebfc39af860fa0d3d4b1acebf55da1a11134f52b599c0` |
| mime_registry.cpp | 483 | `5dcce79b100ddb8b540780405b546696f57794f65f03ae39f5d55d26b56a0802` |
| TestPage.cpp | 1163 | `8163aa0cbf6b9b8bfc521b75c4af56fd01eb744fd0f788a1fba104861d8b6e69` |
| offline_page_strategy.cpp | 1070 | `c2c4291f1d6aa1cf918ce98a8429ad9aced82dc64b6bfd1c6efecdc0db715545` |
| pal_services.cpp | 475 | `fe5016a0941a805f9831fd8cfe60f4d89d482082a36f8b0b9c1c9698f2dd1cf7` |
| screen_properties.cpp | 562 | `83e0e0ed920e18e7d64a04944de2526f305e5abf0fb346086693fca1dabb02db` |
| system_fonts.cpp | 571 | `6b4ab9f3a703bc343139b2253abeb76680d31b79667a128f2bb3c50106dd41ec` |

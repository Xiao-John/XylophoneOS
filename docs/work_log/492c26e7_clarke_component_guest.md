# 492c26e7 clarke component guest

2026-12-13，基线 `bb8caaae`。ClarkE runtime 线为
[组件链接器](../../src/ports/webkit/page/link_component.py)增加
[独立客体入口](../../tests/webkit_component_guest.py)，每次选择一个组件。

## 执行方式

将 `$TARGET` 指向该组件的正式链接目录，`$KIT` 包含 `sdk/` 和 `profile.json`。
配置回执来自 `configure_software.py`，完整归档回执来自 `record_archive.py`。
指定 `--prepared` 时额外核对原展开目录的清单、所选源文件和离线策略的
`TestPage.cpp`。回收展开目录后可省略此项，此时根据源锁、平台文件、
组件源清单与图回执核对，报告中 `prepared_rechecked` 为假。

```sh
python3 -B tests/webkit_component_guest.py \
  --component "$COMPONENT" --system "$SYSTEM" --target "$TARGET" --sdk-kit "$KIT" \
  --configure-receipt "$BUILD/xos/configure.json" --archive-receipt "$ARCHIVE/archive.json" \
  --prepared "$PREPARED" --output "$GUEST"
```

| 组件 | 参数 | 串口完整行 |
|---|---|---|
| `keyed_coding` | 无 | `XOS_WEBCORE_KEYED_CODING_PASS` |
| `system_fonts` | 无 | `XOS_WEBCORE_SYSTEM_FONTS_PASS` |
| `offline_page_strategy` | 无 | `XOS_WEBCORE_OFFLINE_STRATEGY_PASS` |
| `offline_page_strategy` | `--foreign` | `XOS_WEBCORE_OFFLINE_FOREIGN_PASS` |
| `keyboard_events` | 无 | `XOS_WEBCORE_KEYBOARD_EVENTS_PASS` |
| `mime_registry` | 无 | `XOS_WEBCORE_MIME_REGISTRY_PASS` |
| `screen_properties` | 无 | `XOS_WEBCORE_SCREEN_PROPERTIES_PASS` |
| `pal_services` | 无 | `XOS_WEBCORE_PAL_SERVICES_PASS` |

## 输入与资源

- 只接收 `component_linked`、`compile_only=false`、`link_exit=0` 且组件名匹配的
  `<component>_link.json` 和 `<component>.elf`。核对 ELF 摘要与程序头、
  夹具、所有者线程、相关补丁、平台文件、编译器包装、配置及链接脚本。
- 启动前和结束后验证 glibc C++ SDK 的完整配置与树、链接工具及运行库绑定。
  比对配置、归档和链接回执中的 CMake 缓存、编译命令、生成配置头、Ninja 图，
  以及五个引擎归档和十八个依赖归档。薄归档还需匹配成员内容摘要。
  独立核对系统清单、ISO 和 ELF，运行期间发生的变更会阻止发布通过结果。
- 在输出目录下新建临时稀疏 FAT32 盘，容量按现有 FAT32 工具的范围和 ELF
  字节数选择。仅导入 `/PROBE.ELF`，从根目录和簇链直接计算读回摘要。
  离线策略在同一客体内顺序执行两次，各自要求唯一的正确标记、唯一的正常退出、
  退出码为零和与基线相同的 `free`、`tasks`、`completions`。
- 成功与异常路径均回收临时盘。输出保留 `report.json` 与最多 1 MiB 的
  `guest.serial.log`，记录完整串口摘要和截断状态。通过状态为 `passed_subset`，
  仅覆盖本次选中组件，`local_page` 仍为 `not_run`。

## 定向检查

```sh
python3 -B tests/webkit_component_guest.py --help
python3 -B tests/webkit_component_guest_test.py -v
```

[十二项宿主测试](../../tests/webkit_component_guest_test.py)通过。使用小型 ELF、
临时回执和模拟的 SDK 检查与客体响应，覆盖七组件输入、编译态拒绝、错误图与
脚本、源码变化、归档与 ELF 不匹配、ISO 变化、错误标记、异常退出、
资源变化、运行期间换图及清理路径。

另在临时目录独立构建仓库 FatFs 宿主工具，向新建的稀疏 FAT32 盘导入
10,485 字节的多簇样本。直接读回摘要一致，加入第二个文件后入口按预期拒绝。
临时盘实际分配 1,097,728 字节，目录已回收。随后复用
[整页与单文件共享的流式读取器](ece0f2ac_clarke_webcore_guest_staging.md)，
客体准入重新核对返回的摘要，并记录读取器自身摘要，12 项宿主测试复跑通过。此次宿主检查没有运行真实 WebCore
组件，完整链接与 QEMU 结果由主代理另记。

## 大程序的加载时间

与整页入口对齐，`--timeout` 限定每次 `exec-file` 的加载和运行时长。
默认 120 秒，可选 120 至 600 秒。回执记录所用秒数。
加入上下界、非整数与实际参数传递测试后，组件回归共 13 项通过。

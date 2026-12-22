# fb99e605 · ClarkE WebCore archive receipt

2026-12-13。验收基线 `8e8e18e9`。本组负责 `src/ports/webkit/page/record_archive.py`
和 `tests/webkit_archive_receipt_test.py`，为新构建生成[整页链接器](b7b0a932_clarke_local_page_link.md)
可读的 `archive.json`。沿用已配置的 CMake Ninja 软件图、XOS 的 `cc` 和 `cxx` 包装器、
同一份 glibc C/C++ kit 和先前准备的锁定 WPE 源码。

```sh
python3 src/ports/webkit/page/record_archive.py --prepared "$PREPARED_OUT" \
  --build "$WEBKIT_OUTPUT" --sdk-kit "$XOS_SDK_KIT" --output "$ARCHIVE_OUT"
```

默认先检查待办。有未构建目标时返回 `pending_build`。使用新输出目录并加
`--incremental --jobs 1` 可完成增量。记录器运行 WebCore 和五个引擎库的真实目标，
结束时再次要求 Ninja 无工作，不调用 CMake 重配。若配置、源锁、源码准备或工具
发生变化，先按新输入重新配置。原始构建日志在输出目录至多保留 4 MiB，完整
诊断流摘要和落盘部分摘要分列。

## 归档边界

- 复用链接器对静态 glibc SDK、工具、源锁和目标架构的校验。核对 CMake 配置，
  用 WebCore 的实际编译参数预处理 `config.h`，检查 XOS x86-64、软件 Skia、
  HarfBuzz 和禁用的 JIT、WebAssembly、WebGL、WebGPU。
- 读取 `ninja -t query` 的实际对象顺序。普通归档按 GNU ar 成员偏移流式读取，
  thin 归档按引用对象读取。这两种格式都逐项与 Ninja 产物比对。对同一归档的
  有序二进制成员摘要再次求 SHA-256，保留 `ninja_objects_sha256`。
- 编译数据库绑定 C/C++ 目标驱动和生成单元，记录生成图和 Ninja 日志的摘要。
  流式读取 `ninja -t deps`，在有效成员依赖中查找五个库的 12 个原始单元、
  `HTMLNames.cpp` 和 `JSDocument.cpp`。其中八个对象用 GNU nm 检查实际命名空间、
  页面绘制、解析和引擎方法的全局定义。这些见证与准备目录内的实际字节绑定。
- 所有检查和链接器的输入复核通过后写 `full_static_archive_passed`。源码锁改变时用
  `--archive-receipt "$ARCHIVE_OUT/archive.json"` 指定同图新回执。页面链接和客体
  分别保留 `not_run`，后续按[本地整页流程](../../src/ports/webkit/page/README.md)
  取得独立资格。

## 本轮实测

Python 3.12.15、CMake 4.4.4、Ninja 1.13.2、x86_64-elf GCC 16.2.0 和 GNU
Binutils 2.47.20260726。执行
`python3 -B -W error tests/webkit_archive_receipt_test.py -v`，6 项通过。
使用临时目录及实际 `cxx` 包装器编译小型静态库，覆盖首次待办、增量、再次无工作、
持续脏图、编译失败、统一编译单元的实际依赖和符号，验证普通与 thin 归档对象顺序、
启用 JIT 的有效宏、缺失源码和不完整见证的拒绝。另执行
`python3 -B -W error tests/webkit_local_page_link_test.py -q`，9 项通过。

只读核验实际 WPE 2.54.2 准备目录的清单与历史 `41395a19…` 一致。
用空构建路径执行入口，在缺少 `CMakeCache.txt` 时得到 `preflight_failed`。
本组未运行完整 WebCore 构建、页面链接和客体。下一步对匹配的真实 Ninja 构建执行
上述记录命令，检查生成的归档回执并交给本地整页链接器。

# b164fd21 clarke webcore mime registry

2026-12-13，工作树基线 `bb8caaae2c46`，上游 WPE WebKit 2.54.2。
[MIME 补丁](../../src/ports/webkit/page/mime_registry.patch) 在
`XOS_WEBCORE_SOFTWARE` 分支选入 `platform/xos/mime_registry.cpp`。

## 双向映射

XOS 软件图使用内建只读表，每条记录含一个规范类型、一组按优先级排列的无点
后缀和可选 MIME 别名。三个查询入口共享同一张表，按 ASCII 忽略大小写。
共 49 个规范类型、26 个别名、68 个不同后缀，覆盖 HTML、CSS、脚本、JSON、
XML、WebAssembly、图像、字体、音视频、字幕、文档和常见归档。

- `mimeTypeForExtension` 返回规范类型。空值、未知后缀返回空字符串。
  文件名继续交给 WebCore 的 `mimeTypeForPath`，识别失败时回退到
  `application/octet-stream`。
- `extensionsForMIMEType` 返回全部后缀。别名与规范类型共用顺序，
  `allowedFileExtensions` 可以用去掉前导点的用户输入去重。
- `preferredExtensionForMIMEType` 返回首选后缀。`text/plain` 沿用
  WPE 的命名策略，给无后缀的纯文本文件保留原名，后缀全集仍为 `txt` 和 `text`。
- `isApplicationPluginMIMEType` 与 WPE 的 XDG 后端一致，返回假。
  XOS 桌面当前没有浏览器内置插件。资源识别和媒体解码能力分别验证。

## 定向验证

在已重放至 `upstream_pal_services.patch` 的准备树局部副本上，使用 GNU patch
2.8.1 运行以下命令。副本只含原始 CMake 文件、两个键盘源文件和所需父目录。

```sh
page=src/ports/webkit/page
gpatch --batch --fuzz=0 -N -p1 -d "$COPY" < "$page/keyboard_events.patch"
gpatch --batch --fuzz=0 -N -p1 -d "$COPY" < "$page/mime_registry.patch"
gpatch --batch --fuzz=0 -R -p1 -d "$COPY" < "$page/mime_registry.patch"
gpatch --batch --fuzz=0 -R -p1 -d "$COPY" < "$page/keyboard_events.patch"
```

正反应用均为零偏移、零 fuzz。每步撤销后均与对应输入逐字节一致。
CMake 4.4.4 的 `-P` 模式执行真实平台表中的软件条件与源文件列表片段，
开启时键盘与 MIME 各选入一次，关闭时两者均未选入。另在独立副本上对 MIME
补丁单独正反重放，逐行检查表中的类型名、别名和后缀唯一性、大小写及数组容量。
串行验证的临时文件共分配 77,824 字节，两个临时目录均已回收。

| 输入 | SHA-256 |
|---|---|
| `mime_registry.patch` | `cef8a8b40b9f7385c7aa9d4600d3fa09596ee1f25948cb8bc05cc35076839337` |
| `platform/xos/mime_registry.cpp` | `b0ccca56cbc54d7be4eed27902a8bcbe5865b4046e18871dbedcd1be829da3a4` |
| `tests/fixtures/webkit/mime_registry.cpp` | `85bd8248d2b9af8fbb9fe24f3e6167bfa132f266d049cf7fcd0ee1bfd292875b` |

## 客体验收范围

[组件探针](../../tests/fixtures/webkit/mime_registry.cpp) 在页面所有者线程
初始化 JSC 和 WTF。无附加参数，依次检查后缀往返、MIME 别名、空值与未知值、
媒体映射优先级、路径推断、文件名修正、复合后缀保留、表单类型和扩展名去重、
浏览器插件查询。成功时只打印 `XOS_WEBCORE_MIME_REGISTRY_PASS`，退出码为零。
本次定向检查覆盖补丁和源表，实际目标编译、链接与 QEMU 由主代理统一执行。

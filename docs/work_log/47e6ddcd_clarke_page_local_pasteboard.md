# 47e6ddcd · ClarkE 文档内文本剪贴

2026-12-13。导航线负责 `src/ports/webkit/page/local_pasteboard.patch`、
`tests/fixtures/webkit/local_pasteboard.cpp` 及本记录。核对 WPE WebKit
2.54.2 的 `Editor`、`DataTransfer` 与 `Pasteboard`，补齐 XOS 软件页的
文档内文本读写、暂存交接和隔离。主代理负责锁、构建、客体验收及发布。

## 定位

锁定源码的 `Sources.txt` 已包含通用 `Pasteboard.cpp`、
`PasteboardCustomData.cpp`、`StaticPasteboard.cpp`、`DataTransfer.cpp`、
`Editor.cpp` 和 `WebContentReader.cpp`。逐项核对配置生成的
`xos/index.json`，这六项各一份。上游 `SourcesWPE.txt:46–47,62,118` 的
编辑、读取、剪贴板后端均未选入 XOS 图。`Pasteboard.h:411–415` 已为当前
平台提供内联析构。缺口由源表、定义和调用点确认，待整页目标链接复核。

- `editing/Editor.cpp:464–519,1607–1673` 分别处理剪贴事件、默认复制和粘贴。
  `dom/DataTransfer.cpp:487–513` 将 `StaticPasteboard` 暂存内容提交给独立
  后端。事件读写权限、失效操作及来源标识沿用 WebCore。
- `testing/TestPage.cpp:54` 传入空页面 ID，`dom/Document.h:2640` 的每份
  文档各自拥有编辑器。`dom/Document.cpp:8375–8384` 为不透明来源提供文档
  唯一标识。XOS 编辑器按需建立存储，检查页面 ID 与上述来源标识。
  清除编辑状态、替换来源或销毁所有者会使旧弱句柄失效。仅传上下文的工厂
  每次创建私有实例，空上下文和重复 ID 均不会自动共享数据。

## 数据与范围

软件源表复用 `editing/glib/EditorGLib.cpp` 的选择和粘贴路径，以及
`editing/glib/WebContentReaderGLib.cpp` 的纯文本片段生成。新增的
`platform/xos/local_pasteboard.cpp` 通过上游 `PasteboardCustomData` 保存一个
有序文本项，最多 16 种类型，每个类型名最多 128 个 UTF-16 码元，公开文本与
同源自定义文本合计最多 262144 个 UTF-16 码元。先验证整个新项目再替换，拒绝
时保留上一版本。剪切在确认写入且有非空纯文本后才删除选择内容。

普通粘贴只生成文本片段。网页暂存的 HTML 可作为类型化字符串保存，粘贴不把
它解释成富文本。URL 类型限无凭据的 HTTP(S) 地址，并遵守忽略 URL 的读取策略。
文件、图片二进制、字体样式、系统剪贴板、跨进程共享及拖放各需独立接入。
当前配置 `ENABLE_DRAG_SUPPORT=0`，生成的 `Settings.cpp` 默认关闭异步
Clipboard API。这里沿用上游的字体命令默认处理。

## 验证

1. 复制本补丁涉及的九个既有源文件及相关 CMake 列表到独立临时目录。
   GNU patch 使用 `--fuzz=0 -p1` 正向预检、应用、反向还原均无偏移，重复
   应用和人为修改复制调用点的预检均拒绝。还原文件逐字节相符，临时目录已回收。
2. CMake 脚本模式复核源表片段，软件模式只增加上述三个单元，关闭后源表保持
   一致。Clang 对取出依赖头、指定平台宏的源码副本做预处理，核对 XOS 上
   35 个非内联方法的名称和重载数量，以及 GTK/WPE 既有读取分支。
3. `local_pasteboard` 夹具由 `clarke::run_page_owner` 无参数执行。覆盖 Unicode
   选择、UTF-8 回读、读取策略、暂存转交、同源自定义数据、清空、超限拒绝、
   过期句柄和匿名文档隔离。成功条件为退出 0 并打印
   `XOS_WEBCORE_LOCAL_PASTEBOARD_PASS`。夹具直接使用选择数据和上游暂存对象，
   实际 DOM 事件分发与键盘交互须另验。此处的自验未执行目标编译和客体。

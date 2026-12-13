# c444deaf · ClarkE 键盘事件分流和修饰键

2026-12-13，ClarkE 导航线负责
`src/ports/webkit/page/keyboard_events.patch`、
`tests/fixtures/webkit/keyboard_events.cpp` 与本记录。对照锁定 WPE WebKit
2.54.2 的 `EventHandler` 调用及平台源表，复用上游的按键事件分流与
修饰键状态读取。主代理负责软件源锁、全图构建、客体验收与发布。

## 上游调用与实现

`testing/TestPage.cpp:46–72` 建立页面，`page/LocalFrame.cpp:207`
创建事件处理器。`page/EventHandler.cpp:3252,4076` 读取当前修饰键，
第 4300、4378 行分别用原按键的副本生成 `RawKeyDown`、`Char`。
`Sources.txt` 已包含事件处理器与通用 `PlatformKeyboardEvent.cpp`。
通用文件已有主线程修饰键存储和写入逻辑，补丁对 XOS 开启同一存储的读取。

软件源表增加 `SourcesWPE.txt:103` 选用的
`platform/libwpe/PlatformKeyboardEventLibWPE.cpp`。上游已用
`USE(LIBWPE)` 包住平台头和键码转换。分流函数在兼容模式下照常提前返回，
并按 `PlatformKeyboardEvent.h` 中输入法字段的声明条件读取该字段。
此次定位来自调用点和源表比对。历史局部链接报告未列出这两个缺失符号。

## 分项验证

- 取锁定源码中的三个目标文件和平台源表副本，在临时目录使用 GNU patch
  2.8.1、`--fuzz=0` 正向预检、应用和反向还原，均无偏移。还原后逐字节
  匹配原文件。重复应用和改动输入法条件后的应用均按预期拒绝。
- 用 CMake 4.4.4 脚本模式检查源表片段。软件模式只新增一个分流单元，
  通用键盘事件和事件处理器各一次。关闭软件模式后源表与补丁前一致。
- 对移除依赖头、手工指定平台宏的副本做 Clang 预处理，覆盖 XOS、
  libwpe、WPE Platform、GTK 和未启用上述平台的配置。XOS 输出包含
  两个方法，排除 libwpe 头与键码调用，以及输入法字段和读取。临时副本已回收。
- `keyboard_events` 夹具无参数运行，经 `clarke::run_page_owner` 检查六种
  修饰键、组合和清除、Unicode 文本分流、兼容模式、合成按键及副本属性。
  成功时退出码为 0 并打印 `XOS_WEBCORE_KEYBOARD_EVENTS_PASS`。此处仅完成
  补丁、源表和条件检查，目标编译及客体执行待集成验证。硬件键盘事件输入和
  输入法接入另行验证。

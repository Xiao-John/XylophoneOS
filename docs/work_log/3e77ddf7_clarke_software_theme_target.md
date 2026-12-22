# 3e77ddf7 clarke software theme target

2026-12-13，基线 `182b02be`。ClarkE runtime 线在 WPE WebKit 2.54.2 的
[软件主题补丁](../../src/ports/webkit/page/software_theme.patch)中接入上游
Adwaita 控件和滚动条。补丁 SHA-256 为
`07cc45c145a1c92600344b72f7cf5d098aea9b3a61a012689c229c197d8bcddf`。

## 选择与边界

旧软件图有 `RenderTheme.cpp` 与 Skia 绘图上下文，缺少主题单例和本地滚动条实现。
对照上游 `OptionsWPE.cmake`、`PlatformWPE.cmake`，将两处接线放进
`XOS_WEBCORE_SOFTWARE` 守卫。

- `Source/cmake/OptionsJSCOnly.cmake` 在 CPU Skia 前置检查后设置并导出
  `USE_THEME_ADWAITA`。CMake 选择样式输入时已经能读取该变量，生成的
  `cmakeconfig.h` 同时供 WebCore 各翻译单元使用。`ControlFactory.cpp`
  关闭原有空工厂分支，`GraphicsContextSkia.cpp` 改走 `Adwaita::paintFocus`。
- `Source/WebCore/PlatformJSCOnly.cmake` 引入 `platform/Adwaita.cmake`，
  由上游维护主题源表、私有头和资源依赖。`RenderThemeAdwaita.cpp`、
  `ThemeAdwaita.cpp`、`ScrollbarThemeAdwaita.cpp` 和 `ControlFactoryAdwaita.cpp`
  提供主题单例、滚动条及控件工厂。通用 `ScrollbarsController.cpp` 已在 XOS
  选择其创建入口，额外编入 WPE 的 `ScrollbarsControllerGeneric.cpp` 会重复定义。
- `RenderThemeAdwaita.cpp` 无条件包含 `UserAgentScripts.h`，因此保留
  `ModernMediaControls.js` 与 CSS 的生成依赖。GTK、WPE、GLib 及协调图形
  仍沿用上游的独立条件。媒体播放、桌面主题设置和所有控件的可用性尚待各自验收。

## 定向检查

GNU patch 2.8.1 对已应用至 `custom_function_registry_include.patch` 的锁定源文件
局部副本执行正向和逆向检查。两文件均零偏移、零 fuzz，逆向结果与原件逐字节一致。

```sh
gpatch --batch --fuzz=0 -N -p1 -d "$COPY" < src/ports/webkit/page/software_theme.patch
gpatch --batch --fuzz=0 -R -p1 -d "$COPY" < src/ports/webkit/page/software_theme.patch
```

在正向应用后，以 CMake 4.4.4 的 `-P` 模式执行临时脚本。脚本读取补丁后的
选项段和平台 include 段、原版 `WebKitFeatures.cmake` 的配置头生成宏、
WebCore 的现代媒体控件输入表和上游 `Adwaita.cmake`。三组检查结果如下。

| 软件图 | CPU Skia | 观察 |
|---|---|---|
| 开 | 开 | 配置头有 `USE_THEME_ADWAITA 1`，保留 `SourcesXOSSkia.txt`，Adwaita 源表 15 个不同单元与对应私有头全部存在，三个搜索目录匹配 |
| 关 | 关 | 普通 JSC 配置头、主题源表和用户代理资源均未加入 Adwaita |
| 开 | 关 | 既有 CPU Skia 前置检查拒绝配置，符合预期 |

核对了 `themeAdwaita.css`、现代媒体控件 23 个 CSS、76 个 JS 和 29 个图标输入，
以及 `UserAgentScripts.h` 对应的 `RenderThemeAdwaita.cpp` 依赖。临时副本已回收。
该检查覆盖 CMake 选择与源文件存在性。完整配置、目标编译、链接及像素客体尚未执行。
下一步用更新后的软件源锁重放补丁，重新生成全图配置和用户代理头，核实同一配置中
三个主题入口和控件工厂各只有一个定义，再执行本地页正反例。

纳入软件源锁后，本步锁摘要为
`75aad4888e36f53fb762fe490f3af2bcb891da7d4b4e2e609bd4776a64d6e2c1`。
在原始 2.54.2 归档上按基础锁和软件锁从头重放至本补丁，GNU patch 的两处变更均无偏移、零 fuzz。

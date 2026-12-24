# ee6629aa · ClarkE WebCore 内建图像资源

2026-12-13。负责 `src/ports/webkit/page/image_resources.patch`、
`tests/fixtures/webkit/image_resources.cpp` 和本工作记录。沿用锁定的 WPE WebKit
2.54.2 内建图像，通过软件图的构建依赖嵌入六个 PNG，在 XOS 上经 WebCore 及
Skia 验证尺寸和像素。源锁、组件清单和目标构建交由集成组同步。

## 实现与证据范围

当前 `ImageAdapter.cpp` 在 XOS 下对任意名称记录警告并返回空位图。
`CachedImage.cpp` 对缺图、`RenderTheme.cpp` 对文本框拖动手柄和
`ScrollView.cpp` 对平移图标均会调用这个入口。补丁在
`PlatformJSCOnly.cmake` 的软件图内复用 WebKit 生成 XMLViewer 资源的
`JavaScriptCore/Scripts/xxd.pl`。每张图单独依赖对应 PNG 和脚本，生成到
`WebCore/DerivedSources`，由 `WebCore_SOURCES` 纳入 `WebCoreGeneratedSources`。

XOS 分支按固定名称匹配资源，交给 `SharedBuffer` 和 `BitmapImage::setData`。
未知名称保留原有警告和空图回退。该入口负责引擎内建图标，网页 CSS 外部图片
仍走资源加载器。

`image_resources` 夹具通过 `page_owner.hpp` 启动，逐张检查 WebCore 尺寸、帧数、
`nativeImageAtIndex(0)` 的 Skia 栅格尺寸和一个采样点。缺图的三个倍率取同一
蓝色细节，平移图标取中心点，两个手柄取半透明笔画。以 `missingImage@4x`
检查原有空图回退，预期一次警告。全部成功后输出
`XOS_WEBCORE_IMAGE_RESOURCES_PASS`。

## 已执行验证

2026-12-13 在 macOS arm64 以 Python 3.12.15 的 `TemporaryDirectory` 复制两个
补丁目标，GNU patch 2.8.1 用 `--batch --fuzz=0 -N -p1` 成功应用。抽出补丁的
构建规则，以 CMake 4.4.4 的无编译语言项目生成 Ninja 依赖图，核对六个输出、
各自的 PNG、脚本和生成目标依赖。直接运行生成图列出的 Perl 命令，
将六个头反解析为字节，与上游文件逐一比对共 2769 字节，全部一致。
临时目录核对时占用 108 KiB，检查后已清除。

另从夹具读取六组预期值，以宿主 libpng 1.6.59 解码图像，再用 Python 独立
复原 PNG 滤波和调色板。两条路径的尺寸和采样值均与夹具一致。

- 补丁 SHA-256 为 `19b4d3eb4a4ab8f975cd1ded5b3b403d415660734bbdc706a5702ac5e1636ebf`。
- 夹具 SHA-256 为 `a83389d7e97f22e5a1acf33b4002a81697f2f5e938226eae063df810af423dab`。

## 目标编译

在前序补丁之后调整 CMake 锚点行号并重新核对正反重放。用上游 `xxd.pl` 为
六个原件生成头文件，使用软件页实际生成头、XOS C++ SDK 和 WebCore 参数编译。
以下两个 x86-64 ELF 对象均无编译诊断。归档链接和客体 Skia 像素回读另验。

| 对象 | SHA-256 |
|---|---|
| ImageAdapter.cpp | `85fe35503addd7fbb1ade3874b80340a568644cbc8de048d6ccc2cd8e0474164` |
| image_resources.cpp | `59424203b06946e27bcb7c264f00f4c45d0553de3ab2be006e4580ca611d6c60` |

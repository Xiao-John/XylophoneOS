# d91c071c clarke local accessibility tree

2026-12-13，按 `STATE_L.md` 分工核对 XOS 软件页无障碍缓存、角色与名称更新，
接入适用于单进程页面的上游 WebCore 平台实现。

## 来源与接线

WPE WebKit 2.54.2 软件图的编译数据库与生成源已把 `AXObjectCache.cpp`、
`AXCoreObject.cpp` 和 `AccessibilityObject.cpp` 等通用实现编入统一源，
其中缓存实现在 `UnifiedSource-accessibility-7.cpp.obj`。创建对象会调用
`attachWrapper`，延迟更新会调用 `platformPerformDeferredCacheUpdate`。
原有图缺少这些平台入口和 `accessibilityPlatformIncludesObject` 等定义。
`PlatformHaiku.cmake` 第 9–10 行复用了上游 PlayStation 的两个源文件。
[本地补丁](../../src/ports/webkit/page/local_accessibility.patch) 在
`PlatformJSCOnly.cmake` 的 `XOS_WEBCORE_SOFTWARE` 分支选入这两个单元，
沿用现有 XOS 的引用计数包装对象、WebCore 的对象筛选和列表选项通知逻辑。

- `AXObjectCache::enableAccessibility()` 在页面所有者线程启用主线程语义树。
  `Document::axObjectCache()` 负责创建，`AXCoreObject::detachWrapper()`
  在对象脱离时清除包装。页面已有的渲染与 DOM 缓存负责计算名称和角色。
- `OS(XOS) && USE(SKIA)` 下用 `Supplement<Page>` 持有可选的进程内观察者，
  通过私有头 `accessibility/xos/local_accessibility.h` 注册、替换或解除。
  注册的观察者接收通用通知、文本修改、加载事件和延迟缓存更新。
  每次投递保留接收者引用，参数只在本次调用中有效。无观察者时仍可查询语义树。
- 按对象 ID 复核缓存归属，检查包装、文档、所属页、活动渲染树和视图。
  处于布局、等待样式重算或关闭阶段时跳过投递。列表选择重定向后再次校验。
  该接口作用于本地页面，桌面辅助技术总线及跨进程服务另行验收。

## 定向验证

首轮以已重放至 `screen_properties.patch` 的锁定源单独验证本补丁和剪贴板组合。
集成时将 CMake 补丁行号按 `text_hyphenation.patch` 的结果顺延一行。以已应用
断字补丁的源目录副本为输入，重放与还原本模块的命令如下。

```sh
page=src/ports/webkit/page
gpatch --batch --fuzz=0 -N -p1 -d "$COPY" < "$page/local_accessibility.patch"
gpatch --batch --fuzz=0 -R -p1 -d "$COPY" < "$page/local_accessibility.patch"
```

GNU patch 2.8.1 正反应用均零偏移、零 fuzz，撤销后与原文件逐字节一致，新增文件
均已移除。CMake 4.4.4 用 `-P` 执行实际平台表中最后一个软件条件块。
开启时两个无障碍单元各选入一次，串行验收还检查三个剪贴板相关单元各一次，
关闭时均未选入。两次临时文件物理分配分别为 28,672 和 364,544 字节，均已回收。

| 文件 | SHA-256 |
|---|---|
| `local_accessibility.patch` | `8a6845ed19913de29e334f5ebb005cff85a7e22d853c631a5f973ab7e0d1eec8` |
| `accessibility/playstation/AXObjectCachePlayStation.cpp` | `5492122e9fb8dc17ac33159f7640da2cc87dc164aa0732c227289e74893269ed` |
| `accessibility/playstation/AccessibilityObjectPlayStation.cpp` | `476057262f62fa00280445cbcde1b0194d00a7f2ed108774b7c245abf5496be6` |
| `accessibility/xos/local_accessibility.h` | `9feb7c9ab5b4e43b4180365c16340a2d7ec3cc9562817193f113a8f19618493e` |
| `tests/fixtures/webkit/local_accessibility.cpp` | `7b400183b27935acc10329b6c97135fa0cc1af2417ef4b28f06ea05157a0b75b` |

## 客体验收范围

[组件探针](../../tests/fixtures/webkit/local_accessibility.cpp) 通过
`page_owner.hpp` 和离线策略建立真实 `TestPage`，无额外参数。
初始按钮文本为 `Other`，检查角色 `button` 及优先于按钮文字的名称 `Save`。
注册观察者后将 `aria-label` 改为 `Send`，校验同一缓存对象、更新和
`TextChanged` 通知。最多推进 16 次事件循环，等待 WebCore 的零延时通知定时器。
探针还直接调用缓存的锚点、加载完成和文本替换入口，核对目标 ID、偏移量及先删
`old` 后插入 `new` 的顺序。解除观察后名称改为 `Done`，同组事件的接收计数
必须保持不变。清空缓存时两个仍被持有的对象均应解除包装。
预期退出码为零，打印 `XOS_WEBCORE_LOCAL_ACCESSIBILITY_PASS`。
## 目标编译

采用同一软件图的真实生成头、编译参数、XOS 静态 C++ SDK 及 GCC 16.2.0。
将涉及的文件在临时目录按上述补丁重放，在原有头文件前选入修改后的头。
两个上游实现和夹具均独立编译为 x86-64 ELF 对象，三份诊断均为空。

| 对象 | SHA-256 |
|---|---|
| AXObjectCachePlayStation.cpp | `441ac406b1aad5be1663ed265f55573e9ca2bba8f82ee920aa6bfaf9a24f476d` |
| AccessibilityObjectPlayStation.cpp | `6c2867142b43ca3ae6013d29d408a30ffa332d2fbf462e763eba450c27ec73d2` |
| local_accessibility.cpp | `07a8673e5784c53a80c218081ffe570817e22071c4937956e57a1729be2619eb` |

完整归档、链接和客体按整合图另验。

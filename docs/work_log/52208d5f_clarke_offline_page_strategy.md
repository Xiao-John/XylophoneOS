# 52208d5f · ClarkE offline page strategy

ClarkE 导航线负责 `src/ports/webkit/page/offline_page_strategy.hpp` 与独立夹具
`tests/fixtures/webkit/offline_page_strategy.cpp`。主代理负责整页接线、实际目标编译、
客体验证和发布。以锁定 WPE WebKit 2.54.2 的 `TestPage` 为入口，在创建页面前
安装独立离线策略。沿用 glibc 静态 profile 和现有 SDK。

## 入口与策略

`testing/TestPage.cpp` 用 `DocumentWriter` 同步注入正文。创建首个 `Page`
就会注册在线状态监听器，因此在 `JSC::initialize()`、`WTF::initializeMainThread()`
之后，`createTestPage` 之前调用 `clarke::install_offline_page_strategy()`。
安装由 WebCore 主线程持有，重复调用确认同一实例，已有其他实例则返回失败。
上游 `TestPage` 提供页面与空客户端。资源策略使用本模块实现。

- 固定离线，保存在线状态监听器。只放行 GET data URL 及当前文档顶层来源
  已登记、无文件内容的 blob。同步调用依赖 `2f953708` 的 XOS
  `ResourceHandle` 路径，异步交给 `SubresourceLoader` 和 `ResourceLoader`。
  排队期间允许样式解析暂停调度，真正启动前复核请求与 blob 有效性。
  移除浏览上下文时取消尚未完成的队列与活动请求。
- WebCore 的 `BlobRegistryImpl` 持有内存内容、切片、引用和撤销状态。
  文件注册与文件回退会拒绝，IndexedDB 临时文件回调使用上游失败值。
  同步失败清空返回体和响应，网络子资源经 `CachedResource` 错误路径结束，
  ping 和预连接均向提供的回调交付失败。
- 剪贴板策略可空，页面无网络指标。测试夹具禁用 WebM 播放。若带有音频输出
  或声明式推送的配置实际要求这些服务，夹具分别以 78 或 79 明确退出。

## 验证进度

2026-12-13 对照锁定源码检查 23 个 WebCore 头的导出清单及 WTF 头路径，
并核对含条件分支的纯虚声明与实现签名。`LoaderStrategy` 29 项、
`MediaStrategy` 1 项、`BlobRegistry` 11 项、`PlatformStrategies` 5 项、
`ResourceHandleClient` 3 项均匹配。此处为源码核对。

目标编译与客体验收接续使用和 `local_page.cpp` 相同的 WebCore 配置及
`testing/TestPage.cpp`。独立夹具用以下两次进程入口分别验证。

| 运行参数 | 验收内容 | 预期成功输出 |
| --- | --- | --- |
| 无 | 创建页面，直接同步加载和 RunLoop 拒绝、暂停恢复及取消、ping、预连接、子资源失败回调、data URL、内存切片、跨来源与撤销拒绝、文件拒绝 | `XOS_WEBCORE_OFFLINE_STRATEGY_PASS` |
| `--foreign` | 已安装策略保持所有权，新安装返回失败 | `XOS_WEBCORE_OFFLINE_FOREIGN_PASS` |

本地页在页面所有者线程完成 WTF 初始化后安装离线策略。若进程已有其他策略，
直接返回 15。链接和客体启动都要求 `offline_page_strategy.hpp` 的实际字节摘要匹配。
在 `bb8caaae` 上重跑链接及客体回执测试，覆盖新绑定缺失及摘要变化。

## 真实目标编译

在 40 补丁的 XOS 交叉配置上，GCC 16.2.0 首次编译发现
`WTF::Vector` 的移除接口为 `removeAt`，两个夹具均在待调度队列处失败。
按当前 Vector 接口在移交持有者后移除相同索引，保留后续元素的相对顺序。
同时显式引入定义 `LocalFrame::view()` 的 `DocumentView.h`。复跑使用同一套
Ninja 生成的头与 WebCore C++ 编译参数，`-Os`，无 JIT。软件源锁
`b608fb1d398b55556744ddbeabc7d3239ee2e3f8a21579362e6413da7869b8e3`，
SDK 清单 `fb3abc452ccf54f7ec0c0d4b0a247fde17c2614f1f6634e5b0c73cd9c718f29a`。
通过整页链接器的公共编译函数分别生成两个夹具和真实的上游测试页对象。
检查四份目标对象及编译器依赖，两个入口重复生成的 TestPage 对象逐字节相同，
四份编译日志均为空。以下是编译结果，待完整静态库链接和客体回调验证。

| 单元 | 依赖计数 | 目标对象 SHA-256 |
| --- | --- | --- |
| offline_page_strategy.cpp | 1070 | `c2c4291f1d6aa1cf918ce98a8429ad9aced82dc64b6bfd1c6efecdc0db715545` |
| local_page.cpp | 1144 | `a86b8a32faec342caddbca7b739f7c38bddd8bdbc89d339d6fbb23e65471961c` |
| TestPage.cpp | 1163 | `8163aa0cbf6b9b8bfc521b75c4af56fd01eb744fd0f788a1fba104861d8b6e69` |

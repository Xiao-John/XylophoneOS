# 3e2e581a · ClarkE WebCore 网络状态通知

2026-12-13。负责 `src/ports/webkit/page/network_state.patch`、
`tests/fixtures/webkit/network_state.cpp` 和本工作记录。在 XOS 上从宿主提供的
`LoaderStrategy` 获取进程可见的连通状态和变更通知，验证策略延后安装与监听行为。

## 复现与接入

WPE WebKit 2.54.2 的实际 `UnifiedSource-platform-277.cpp` 同时编译
`NetworkLoadMetrics.cpp` 和 `NetworkStateNotifier.cpp`。文档和资源加载器通过
`NetworkLoadMetrics::emptyMetrics` 等函数引入该单元。平台图缺少
`NetworkStateNotifier::startObserving` 和 `updateStateWithoutNotifying` 的 XOS 定义。

补丁在 `platform/network/NetworkStateNotifier.{h,cpp}` 实现 XOS 分支。
读取和订阅沿用 `Navigator.cpp`、`Page.cpp` 已使用的 `LoaderStrategy` 接口。
发布前查询返回离线，记录已提前请求的常驻单例。`platform/PlatformStrategies.cpp`
仅在首次发布策略后唤醒等待者。尚未请求过状态时保持惰性初始化。若策略尚不能
提供加载器，之后查询或注册监听时可重试。

首次挂接前发布离线默认值，避免宿主在工厂或注册回调中读取状态时重复进入。
挂接后按宿主的初始快照和主线程通知值更新。分发时分离当前监听列表，
等这轮回调全部结束后再合并新增监听并处理最新值，同值通知自动合并。
全程只经加载器获取状态。离线宿主的 `isOnLine()` 始终返回 `false`。

## 验证与交接

`network_state.cpp` 在独立的页面所有者线程预先注册 A、B 两个监听。
专用宿主只提供状态查询和订阅，其余必需接口一经调用即退出。首次发布在线状态
应自动送达 A、B。切换到离线时，监听 A 新增 C 并重入发布两次在线值。
预期当轮仍按离线分发给 A、B，下一轮三个监听均收到在线值。最后重复发布离线，
期望整个记录为 `ABabABCabc`。大写表示在线。重复设置同一平台不应产生第二个
订阅。全部检查通过后输出 `XOS_WEBCORE_NETWORK_STATE_PASS`。

在 macOS arm64 上仅复制三个补丁目标到独立临时目录，以 GNU patch 2.8.1 的
`--batch --fuzz=0 -N -p1` 应用成功。剔除新增 XOS 条件分支后，按空白分词
核对其余内容与原文件相同。临时目录核对时占用 16 KiB，已回收。
另用脚本对照上游头的 29 个 LoaderStrategy 和 5 个 PlatformStrategies 纯虚声明，
包含条件编译分支，逐一匹配夹具重写签名。夹具所引入的四个 WebCore 头已在
当前构建的 `WebCore/PrivateHeaders/WebCore` 下核实。

- 补丁 SHA-256 为 `25125f34984c17da7a326ae2e44c991995534fe1cdc448aaaad1aae0f6c908dc`。
- 夹具 SHA-256 为 `b5a0240fb9d42af400a085eee7b1a93f3aa532d88689a10f20ada3b5cf99203b`。

以上为补丁及接口静态检查。源锁、组件清单和目标执行由集成组跟进。
现图相关单元为 `UnifiedSource-platform-24.cpp.obj`、
`UnifiedSource-platform-277.cpp.obj` 和 `UnifiedSource-loader-18.cpp.obj`。
XOS 链接、回调顺序和客体结果仍待实测。

## 交叉编译

使用软件图的 WebCore 实际编译参数、生成头和 XOS 静态 C++ SDK 编译三个单元。
首次单文件检查时，`PlatformStrategies.cpp` 从原准备树读取了旧的通知器声明。
将变更后的头加入私有头与网络头搜索路径后复跑通过。三份成功诊断为空。

| x86-64 ELF 对象 | SHA-256 |
|---|---|
| PlatformStrategies.cpp | `f7557af87af03405151262bdfc097fe37eba94069520b45a6682d378e243f039` |
| NetworkStateNotifier.cpp | `1bd35133859afdb0f7d4641a2b106bd8eac8eb4806188b1d126193519e7ecf3b` |
| network_state.cpp | `5dd4aea3c77b772ec329e9d8a531c79359ba29815609387b62e72056f588f839` |

已从原始 WPE 2.54.2 源包完整重放含本模块在内的 46 个补丁，零偏移、零 fuzz。
完整图及客体回调按最终软件锁另验。

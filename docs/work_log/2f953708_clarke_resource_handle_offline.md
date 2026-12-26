# 2f953708 · ClarkE offline ResourceHandle

ClarkE 导航线负责 `src/ports/webkit/page/offline_resource_handle.patch`。
基线 `182b02be` 和锁定 WPE WebKit 2.54.2。上游
`Source/WebCore/platform/network/ResourceHandle.cpp` 优先查找已注册的
处理器。保留此顺序，使 `BlobRegistryImpl` 继续提供内存 blob 的同步与异步加载。
`OS(XOS)` 下同步 GET data URL 使用 `DataURLDecoder` 和
`ResourceResponse::dataURLResponse`。解码失败返回一般错误，外部资源返回
携带失败 URL 的访问控制错误，两者均清空输出内容。

异步 data URL 由上层 `ResourceLoader` 解码。直接落到平台的异步请求通过
上游 `scheduleFailure` 与 `failureTimerFired` 投递 `wasBlocked`，无效 URL
保留 `cannotShowURL`。初始延迟与之后的暂停、恢复使用同一个计时器，取消会
撤销待投递的失败并清除认证状态。平台禁用凭据存储并拒绝认证质询。

2026-12-13 在 `TemporaryDirectory` 下按相对目录复制这一个上游文件，
GNU patch 2.8.1 以 `--batch --fuzz=0 -N -p1` 正向预检与应用均通过，
无偏移。重复正向预检拒绝，`--batch --fuzz=0 -R -p1` 反向恢复后逐字节相同。
另将副本的 `platformSetDefersLoading(defers)` 换名，第三段预检按预期失败。
原文件哈希复核一致，临时目录已移除。

| 对象 | SHA-256 |
| --- | --- |
| 原文件 | `cc8ee9358786a0958b92c441bab81561a0f46d308c04d0b8fb66253e53630fe1` |
| 应用后 | `183a4695a24aba007b2adf06b9756fe4f53dea8d50357265137c2a3c376c974d` |
| 补丁 | `5dff41273976f10dc11cc6f68e455020f4217ec9e329030d224e05629dee51b5` |

以上证据覆盖补丁可复现性。主代理接续更新来源锁并运行
`src/ports/webkit/page/prepare_source.py`、目标编译、链接及客体回调验收。

重放时以锁定的原始 WPE 源档执行
`python3 src/ports/webkit/page/prepare_source.py --archive "$WPE_ARCHIVE" --output "$PREPARED" --patch gpatch`。
软件锁 SHA-256 为 `8b71333f631f4e4f1b9433f48bf1f0a01980398439295cd1092171cebd8bf77b`。
完整准备得到 `source_prepared`，清单 SHA-256 为
`4f49a737fee5969d2dae3801417ed54f28ae9bed2ceade703caa53f4f2ac4232`。

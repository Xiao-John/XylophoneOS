# f6a66da1 · ClarkE PAL 通用平台服务

2026-12-13，ClarkE 导航线负责
`src/ports/webkit/page/upstream_pal_services.patch`、
`tests/fixtures/webkit/pal_services.cpp` 与本记录。对照锁定 WPE WebKit
2.54.2 的 PAL 平台源表、Editor 删除及回取调用，在 XOS 软件图中接入
通用时钟、上游非 Mac 声音接口和实例隔离的删除文本缓冲。主代理负责来源锁、
全图编译链接与客体验收。

## 选源与调用方

[PAL 补丁](../../src/ports/webkit/page/upstream_pal_services.patch)的 SHA-256 为
`bcf8373a813d9201b92ac1ae65a03aa6f13c72f800a5ddb551e6278528cffd74`。
在 `Source/WebCore/PAL/pal/PlatformJSCOnly.cmake` 的
`XOS_WEBCORE_SOFTWARE` 分支，沿用 `PlatformWPE.cmake` 的三个单元。

- `system/ClockGeneric.cpp` 提供 `PAL::Clock::create`，基于 WTF 单调时间
  计算当前进度。视频启用时 `html/MediaController.cpp:64` 调用该工厂。
- `system/Sound.cpp` 提供上游非 Mac 的静音 `PAL::systemBeep`。
  `platform/SystemSoundManager.cpp:52` 在没有委托时调用它。
  夹具仅验证可链接与可调用，缺少音频输出证据。
- `text/KillRing.cpp` 提供编辑缓冲及其分配入口。
  `editing/Editor.cpp:1372` 为每个 Editor 创建独立的 `UniqueRef<PAL::KillRing>`。
  上游非 Mac 分支的删除文本方法为空，XOS 在原接口内保存并回取文本。
  `PALTZoneImpls.cpp` 没有重复定义这两个类的分配入口。

## 删除文本行为

`editing/TypingCommand.cpp:769,916` 与 `editing/Editor.cpp:3788–3805`
分别将向后删除的文本前置、向前删除的文本后置。XOS 使用实例内的
`WTF::Deque<char16_t>`，前置时倒序逐个压入队首，使回取顺序与文档一致。
缓冲只保存当前可回取序列，生命周期随所属编辑器结束，独立于系统剪贴板。

`editing/EditorCommand.cpp:1221–1232` 的两个回取命令先读取文本，随后调用
`setToYankedState`。该通知与 `startNewSequence` 都让下一次非空删除替换旧内容。
替换前允许重复回取。每条序列最多 65,535 个 UTF-16 代码单元。Deque 以二次幂
扩容并为尾迭代器保留一个位置，最大槽位数组为 65,536 个 `char16_t`。
超限即释放该序列并忽略其余片段，直到收到序列边界。这样不会因容量裁掉
半个代理对或回填残缺文本。回取生成独立的 WTF 字符串。

## 定向验证

在临时目录中复制平台源表、`KillRing.h` 和 `KillRing.cpp`。GNU patch
2.8.1 的正向预检、正向应用与反向还原均零 fuzz 且无偏移，三份输入逐字节
恢复。重复正向预检及刻意更改头文件 `setToYankedState` 锚点的预检均拒绝。
准备树原件逐字节复核一致，临时副本已清理。

```sh
patch_file=src/ports/webkit/page/upstream_pal_services.patch
gpatch --batch --fuzz=0 -N -p1 -d "$COPY" < "$patch_file"
gpatch --batch --fuzz=0 -R -p1 -d "$COPY" < "$patch_file"
```

用 CMake 4.4.4 的 `-P` 模式执行 PAL 公开头、依赖和统一源表片段，分别
包含 WPE 与 JSCOnly 平台文件并展开 `Sources.txt`。检查三份公开头各出现一次、
WTF 框架仍在、软件图保留 OpenSSL 摘要源和链接依赖。

| 平台源表 | 展开后单元数 | 时钟、声音、编辑缓冲 |
| --- | ---: | --- |
| WPE | 26 | 各 1 |
| JSCOnly 软件分支关闭，补丁前后 | 20 | 各 0 |
| JSCOnly 软件分支开启，补丁前 | 21 | 各 0 |
| JSCOnly 软件分支开启，补丁后 | 24 | 各 1 |

已核对[独立夹具](../../tests/fixtures/webkit/pal_services.cpp)使用的头文件与
三个接口的方法。待使用同一软件配置编译并链接 XOS 静态归档，在客体无参数运行
`pal_services`。夹具经 `clarke::run_page_owner` 检查时钟起停、调速、前后合并、
补充平面字符及组合音标、编辑器隔离、已回取状态、序列替换、恰达上限、
超限及恢复。预期退出码为 0，成功标记为 `XOS_WEBCORE_PAL_SERVICES_PASS`。

从原始 WPE 归档按完整源锁以 GNU patch 零 fuzz 重放成功。软件锁 SHA-256 为
`ee50aad7b0ffb77f5caeb100f75cf6397183c8817c7965702ce5f4d2cf95485e`，
准备清单 SHA-256 为 `4fbcb657f69d3be6feb4c993db773587a785165accb2eda727cd44c71d6fabf4`。

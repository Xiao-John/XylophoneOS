# 39ef6917 · ClarkE 通用键值序列化

2026-12-13，ClarkE 导航线负责
`src/ports/webkit/page/generic_keyed_coding.patch`、
`tests/fixtures/webkit/keyed_coding.cpp` 及本记录。基于锁定 WPE WebKit
2.54.2，核对软件源表和实际调用方，接入上游通用编解码器并准备 XOS 页面线程
的正反例。主代理负责来源锁、完整配置、目标编译、客体验收及发布。

## 调用方与源表

`Source/WebCore/Sources.txt` 第 190、201、2460 行分别选入
`IDBSerialization.cpp`、`SQLiteIDBBackingStore.cpp` 和 `SharedBuffer.cpp`。
SQLite 后端在读取、写入对象仓库和索引元数据时调用
`deserializeIDBKeyPath` 与 `serializeIDBKeyPath`。
`Modules/indexeddb/server/IDBSerialization.cpp` 第 46、70 行调用
`KeyedEncoder::encoder()` 和 `KeyedDecoder::decoder()`。这里确定的是
软件源表中存在调用方且缺少工厂实现。当前本地页面 ELF 最终引用哪些对象，
仍需以完整归档的链接结果为准。

在 `PlatformJSCOnly.cmake` 的 `XOS_WEBCORE_SOFTWARE` 分支，
紧邻 `4d60afff` 加入的 `LocaleICU.cpp`，独立编译
`platform/generic/KeyedDecoderGeneric.cpp` 与
`platform/generic/KeyedEncoderGeneric.cpp`。两者分别在第 87 和 35 行
提供工厂。现有 `WebCore_FRAMEWORKS` 已含 WTF，其 `wtf/CMakeLists.txt`
列出 `PersistentDecoder.cpp`、`PersistentEncoder.cpp` 和 `SHA1.cpp`。

## 可复现性

以按顺序包含 Adwaita 主题、ICU 地域和离线 ResourceHandle 的准备树为输入，
复制 `PlatformJSCOnly.cmake` 及四个被包含的平台 CMake 文件到临时目录。
GNU patch 2.8.1 的正向预检和应用、反向还原均无偏移且零 fuzz，恢复文件与
原件逐字节一致。重复正向预检及替换 `LocaleICU.cpp` 锚点的预检均拒绝。
结束时已复核原件并清理临时目录。

```sh
patch_file=src/ports/webkit/page/generic_keyed_coding.patch
gpatch --batch --fuzz=0 -N -p1 -d "$COPY" < "$patch_file"
gpatch --batch --fuzz=0 -R -p1 -d "$COPY" < "$patch_file"
```

| 对象 | SHA-256 |
| --- | --- |
| 原平台源表 | `f6b0b813e551efef528e1dabee38524f052b4558c91745fba3f0bc6d57474df5` |
| 应用后 | `40d1958bb93b4b56390bbe8184787a482566417cad7d352c4f18bcb9ece68318` |
| 补丁 | `95cb8798136638f133197409f510e5604ad9be4de43b0cc9252bbe6afc1cfd79` |

CMake 4.4.4 的 `-P` 模式执行源表片段，跳过 Skia 导入目标和头文件布置，
保留四个真实平台 include。软件分支开启时统一源表为 `Sources.txt`、
`platform/SourcesAdwaita.txt`、`platform/SourcesXOSSkia.txt`，关闭时保留
`Sources.txt`。汇合独立源和统一源后，GLib 与 CF 编解码器均为零。

| 软件分支 | 通用编解码器应用前 | 通用编解码器应用后 |
| --- | --- | --- |
| 开启 | 各 0 | 各 1 |
| 关闭 | 各 0 | 各 0 |

## 后续客体验收

[独立夹具](../../tests/fixtures/webkit/keyed_coding.cpp)通过
`clarke::run_page_owner` 初始化 JSC 与 WTF 主线程，调用两个工厂并检验
64 位数、嵌套 UTF-8 字符串、布尔值和含零字节的二进制数据。
同时验证字段类型不匹配、嵌套字段在外层不可见，以及 IndexedDB 的空键路径、
单字符串与字符串数组往返。空输入、无效键路径类型和截断的必需字符串均须拒绝。
已核对头文件导出与接口名称。待使用同一软件 WebCore 配置及 XOS glibc kit
编译、链接并在客体无参数运行，成功输出应为
`XOS_WEBCORE_KEYED_CODING_PASS`。此项仅覆盖键路径序列化，数据库落盘与
再次打开需要单独验收。

软件源锁已收录此补丁，当前步骤的锁 SHA-256 为
`28e538912458b548e47cf580588001f4a9c45975ebee97cce8521c8a3e2923d7`。
从原始源包重放至本补丁，编解码器两项均按预定顺序应用。

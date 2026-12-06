# F26 application volume commit and recovery core

## 本模块

基线：`e50f2d3`（开发始于 `762a21e`，期间 main 的 F11 ABI 文档／共享头更新与
本模块无重叠）。本次交付生产 C++ 元数据根存储核心
`src/user/storage/application_volume.hpp/.cpp`，以及直接使用同一核心的离线消费者
`scripts/application_volume_image.cpp/.py`。接口和限制见
[应用卷核心契约](../contracts/application_volume.md)。

设计采用固定 4 KiB 块、两个交替 checkpoint 和追加式根快照，每份根最多 128 KiB。
卷 UUID、64 位区域坐标、非递减对象 ID 高水位和最近事务摘要均随根持久保存。
新事务先持久化快照，再发布并持久化 checkpoint；两道真实屏障完成后才确认。
提交前失败与提交结果未知分开返回；恢复先 flush 再校验 header 和引用内容，
不把最新已提交根的数据损坏静默降级为旧版本。

这是一块可实际使用的存储底座，尚无目录、文件数据分配、权限、Files 接口或
完整应用卷；64 位块坐标不能等同已交付大文件命名空间。格式是内部实验 v1，
没有公共 ABI 分配。调用者必须独占并串行操作受信卷区域，校验和不提供认证。

## 实际验证

`tests/application_volume_host.py` 编译生产核心与
`tests/fixtures/application_volume_host.cpp`。宿主 fixture 将易失块和持久块分开，
覆盖普通提交与冷恢复、最近事务幂等／冲突、对象 ID 高水位、ENOSPC、输入范围、
损坏拒绝、七处持久边界失败及字节位置超过 4 GiB 的稀疏块坐标。最终一次
ASan/UBSan 检查通过，266 项断言；其中新增的完整但不支持版本的 header 在
已有有效旧根时仍明确返回 `corrupt`。LeakSanitizer 因 executor ptrace 限制关闭。

```sh
python3 tests/application_volume_host.py --sanitize --output "$XOS_F26_BUILD/host"
```

对应 `host/report.json` SHA-256：
`e8764bdc6f0ab22ac2778216d6f958a3bac485bdd3e54803fcc0b1886d3b8dae`。
报告记录生产核心、fixture、runner 和哈希实现的来源摘要。核心另以 C++20、
`-ffreestanding -fno-exceptions -fno-rtti -Wall -Wextra -Werror` 独立对象编译通过。

离线 CLI 基本自查也已通过：创建 1048580 个 4096 字节块的稀疏常规文件，
第二次 `format` 明确拒绝覆盖；提交一份根后 sequence 从 1 变为 2，重新 `inspect`
恢复的 JSON 与提交结果一致。镜像和编译临时目录均在外置临时输出中，检查后清理。
工具用 GCC 14.2.0、C++17、`-Wall -Wextra -Werror` 编译，通过；包装器为
Python 3.12.16。源码和编译器均来自本地，不请求 SDK 或网络。

复现示例中的变量由调用者指向专用输出和测试文件：

```sh
python3 scripts/application_volume_image.py --output "$XOS_F26_BUILD" \
  format "$XOS_IMAGE" 64 00112233445566778899aabbccddeeff
python3 scripts/application_volume_image.py --output "$XOS_F26_BUILD" \
  commit "$XOS_IMAGE" 1 1 2 "$XOS_SNAPSHOT"
python3 scripts/application_volume_image.py --output "$XOS_F26_BUILD" \
  inspect "$XOS_IMAGE"
```

早期 CLI 编译遇到自研 RAII 类型与宿主 `file_handle` 同名，已改为 `owned_file`；
一次手工 smoke 输入多写了两位 UUID，被参数校验拒绝，修正为 32 位后通过。
没有放松生产检查。真实块设备、掉电、DMA、Files、SDK／镜像、权限、客体和 SMP
未在本模块运行，也没有据宿主结果宣告整体 F26 完成。

## 交接

下一步定义实际命名空间／文件数据根的版本布局、对象分配与权限，再提供受信
块后端适配器和 Files 接入；可写映射仍按 F22/F26 契约另行实施。空间回收和
多写入者均未实现，追加空间耗尽返回 `no_space`。调用方在 `outcome_unknown`
后应先恢复、检查最近事务，不自动生成新事务重放。

新增源码采用 Apache-2.0，无新增第三方依赖或 newlib 耦合。全局 `state.md` 由
合并者更新；本分支只交付本记录和独立契约，不改其他模块的契约或共享索引。

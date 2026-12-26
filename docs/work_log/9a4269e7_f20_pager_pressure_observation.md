# 9a4269e7 · F20 供页资源拒绝分类观测

基线 `de7ce45bc2f0b91e39f6c290ddf4d7d87a6b6143`。实际文件页提供者在
`pager_supply` 返回 `resources` 后会尝试释放可选缓存；此前这些拒绝不能区分
用户／树额度和数据／页表分配压力。已有 `[vm2-pressure]` 只覆盖匿名 VM2。
本模块给真实 `pager_complete_fault` 拒绝点补充同口径诊断。

## 生产行为与边界

新增独立 `pager_pressure` helper，复用 supervisor 控制的 process trace 和
现有无堆分配 formatter。每次返回 IPC `resources` 最多输出一条
`[pager-pressure]`，包括：

| 字段 | 来源 |
|---|---|
| `pid`、`generation` | 通过原 token／端点验证的等待接收者。 |
| `provider`、`provider_generation` | 当前实际供页进程。 |
| `cause` | 发生拒绝的原准入、分配、引用或页表发布位置。 |
| `free_pages` | 数据分配拒绝点或页表分配器返回的失败点样本；状态失败在调用者回滚前采样。 |
| `domain` | `budget_admit` 原检查返回的拒绝域；其他类别为零。 |

分类为 `process_limit`、`tree_budget`、`physical_data`、`data_allocator`、
`physical_table`、`table_allocator`、`table_state`、`grant_reference`。例如
零空闲页下的 grant 引用保留错误仍是 `grant_reference`；有空闲页时的分配器
错误不宣称物理耗尽。页表通过已有 `free_pages_on_failure` 输出取样，避免把
内部 prune 恢复后的空闲数记录为失败点。

保持原 `resources` 值、准入顺序、token 可重试性、数据／页表回滚及期限优先级。
若准备后期限已到，仍返回原 stale-token／唤醒 timeout，不输出资源诊断。
成功和源／权限错误同样不输出。关闭 trace 不输出。未改变 syscall、IPC 布局、
容量、对象生命周期或成功发布路径；不增加全局峰值或服务缓存枚举。

与 F22 线程供页线已协调：本模块只修改 admission/allocation/rollback 拒绝点，
不修改其成功后唤醒同页等待者的尾部。helper 位于 `pager_reply_kind` 前。
F22 完整供页 host 在组合时需要提供同签名 helper、`memory_status()` 和接受
第三参 `u64*` 的 `budget_admit` 边界。物理内存和 pager 契约新增独立小节，
避开 F21 缓存回收 PR 的段落；`docs/state.md` 留给合并者。

## 定向验证

```sh
python3 tests/f20_pager_pressure_host.py
ASAN_OPTIONS=detect_leaks=0 python3 tests/f20_pager_pressure_host.py --sanitize
```

宿主 GCC 14.2.0 普通及 ASan/UBSan 均通过。夹具抽取生产 process/thread/IPC
记录、完整 `pager_complete_fault`、helper 与 `copy_bytes`，使用真实 VMA
map 和 format 代码。只替换物理分配、页表、时钟、授权边界、唤醒及 debug 输出，
不把模型结果称为真实客体物理压力。

覆盖八类拒绝、接收者与提供者身份区分、原失败域、分配回滚、原 token 重试、
进程额度先于树检查、关闭 trace、源错误、正常复制、零空闲页下无须新表的
共享 COW 供页，以及准备成功／失败之后到期的优先级。关键页表场景中：
初始三页空闲，数据占一页、临时表占两页，下一张表在零页时失败；内部 prune
及数据释放恢复三页，诊断仍记录 `physical_table free_pages=0`。另一个有
剩余页的失败正确记录 `table_allocator free_pages=6`，未误用回滚后的九页。

初版夹具曾误重定义内联 formatter，并用不被真实 VMA 接受的只读 pager
初始 protection，分别在编译和初始化检查时失败。最终夹具改为替换
`platform::debug_write`，并按真实 pager 初始状态使用 protection 0；生产
诊断代码无需为这些夹具问题改变。以上最终检查全部通过。

锁定 GCC 16.2.0、`x86_64-elf` 通过 SDK wrapper，使用
`scripts/toolchain.py` 的 `COMMON_FLAGS`／`X86_FLAGS` 编译完整 `tasks.cpp`
单对象。输入为当前 kernel/shared 头、独立复制的三份默认生成头，以及
`-ffile-prefix-map`；没有链接或启动镜像。

| 编译输入／结果 | SHA-256 |
|---|---|
| `build_info.hpp` | `506d1718c1895a0fd941bbe2170dfd3d84a44a2273b8edacba8cdff11ac03d21` |
| `user_blobs.hpp` | `a406acf1c5041d026de6917d6412fd9a10925bc920db3ca33430598ca1a4a6d8` |
| `user_images.hpp` | `fb5829e719ec54c55386ab3e9951a6051d690f5b688a387bb4b70b7840628982` |
| `tasks.o`，4,849,080 字节 | `8e5398cff67e23fe44a90a50315d6944df75b26280f31fef52fe301b88512a27` |

生成头从默认 F22 构建复制后独立使用；该编译不继承 F22 的客体或构建资格。
临时头和对象已清理。本轮未运行 guest、完整系统构建或全套回归；未发布原始
日志或二进制产物。后续组合时只需接好 F22 host 边界并按真实组合差异验证。

## SMP 与 F22／F23 组合

本轮受测本地提交为 `8bdbbbfc8b3a34433cd844b8e27199ca16e87524`，
tree 为 `1839336bd5e0c1754c7469099b651fb0adce3ebf`。该冻结输入已包含
main `a958068e2de71dd65a38a62811b5cae7ebbf50b5`、F22 生产提交
`d0bd974337770f73c18ac117cefea3c5117bc441` 和 F23 生产提交
`219cfb1e708529e9659a52a1a183a8efa6f5d003`。这些是实际受测的本地整合
标识；后续发布重建两父关系时，应另行记录公开提交并核对输入，不能把新父关系
当作再次运行的证据。

SMP 主线已用 CPU-local `active_process()` 取代全局当前进程指针。本模块
只把 helper 的两处 provider 身份读取接到该 accessor；夹具补充同签名的
当前进程边界。process/thread 记录继续抽取生产定义，`local_vm_update`
使用真实 `memory.hpp` 类型，不另造旧版记录。F20 拒绝、失败域、回滚和期限
优先级均保留，F22 成功后完成同页等待者的尾部原样合入。两个 host seam 都保留。

冻结后只执行一次 `python3 tests/f20_pager_pressure_host.py`，宿主 GCC 14.2.0
普通配置通过，输出：

```text
PASS production pager pressure causes, identities, allocation-site samples, reply semantics and rollback
```

随后只执行一次完整 `tasks.cpp` 的锁定单对象编译，GCC 16.2.0、目标
`x86_64-elf`，使用当前 `scripts/toolchain.py` 的 `COMMON_FLAGS` 和
`X86_FLAGS`。三份生成头从 F22 冻结默认构建（build ID
`215b78c5c3af7a7c`）复制到独占临时目录；资源头由最终 F23 版本的
`write_resource_profile(generated / "resource_include")` 按默认配置生成。
include 顺序与 `scripts/build.py` 一致，另外为源码和临时生成目录设置
`-ffile-prefix-map`。编译通过，临时头和对象随后清理。

| 本轮编译输入／结果 | SHA-256 |
|---|---|
| `build_info.hpp` | `cba3fd53b1d696e94152996a72dbad836e4106d6c1e637a5a02a60b8a7fc0457` |
| `user_blobs.hpp` | `a406acf1c5041d026de6917d6412fd9a10925bc920db3ca33430598ca1a4a6d8` |
| `user_images.hpp` | `769d456cc3afe0352d40c2c1dbd476841f00e33dc25132bd149b90fac19cc1ed` |
| `resource_include/xos/resource_profile.h` | `e45b619b356c6e3ee7289b05a5bc7680273132fc2e79e302690e35d3a22e9170` |
| `tasks.cpp` | `331d4b44687cd55a82ce7e01f1df193d1a7b85fcca9017be8246f3148d2888e3` |
| `tasks.o`，5,330,032 字节 | `48b0d7fb1f4c530e0c0111f4b4272173093c8d995ebc5f0bc26d051b5d66ab73` |

受测 `src`／`scripts`／`tests`／`config` 子树分别为
`bd851155ff3c3f52efb766d4e2222d7608c4acb0`、
`5bbf9ef3c16c060b53a310e21fa6c7cdaa90b167`、
`660f1974befd8d6b10a9602d9f838a345d8dcc02`、
`cd5442739c9f18282c2f3aae6eb20ac0fcdbd697`，用于后续主线合并的输入一致性
核对。本轮未重跑 sanitizer、guest、完整系统构建或其它模块矩阵；未把 F22
构建／guest 的资格转移为本模块的 guest 结果，也未发布原始日志或二进制。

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

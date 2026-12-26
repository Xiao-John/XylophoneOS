# c026e64f Expand process, thread and descriptor capacity with owned stable tables

> 下述原记录保留组件阶段的源码、测试和待办语境；最终整合结果见本文末尾及[整合验收](4fa47c5e_foundation_integration_acceptance.md)。

## 范围与基线

基线 `8165dce04fdf425566a6100fbd8fc2df49624188`；本组落实 F05/F06/F08。
F01/F07 提供内核元数据页、高半区物理转换和统一 VMA，F02–F04/F09 由独立分支整合。
本提交不修改 `state.md`，不改任何历史冻结报告。最终整合 guest 尚待根代理执行，
本记录中的 host 结果不转写为原生资格。

## 实际改动与取舍

- 进程、线程、完成记录及 VM/fork 伴随事务改为拥有页的稳定 `object_table`；
  默认 64 进程、256 全局线程、128 完成记录。分配、失败回滚、延后回收接入实际
  prepare/destroy/reap/scheduler/IPC 路径，不再依赖 `process_index * 4`。
- 每进程 arena 与全局 thread slot 分离。保留 sys52 mode 0 的 4 线程，mode 1 用
  24 字节显式请求选择 4–32；native CRT 的早期 legacy enable 不阻止 main 在首次
  成功 worker reservation 之前配置。成功预留后固定。PID/TID、join/exit/父身份、
  completion 消费和进程树预算保持原规则。
- native/glibc FD、本地对象和 native 对象锁按 32 槽稳定增长到默认 256；完整 int
  对象索引、u32 引用计数、最高 FD、startup-v3、loader 交接与堆上的 spawn snapshot
  使用同一预算。已有 lease/锁地址在增长中不移动。
- native OPEN 先预留 FD/object，再向 Files 发送可能 O_TRUNC 的请求，确保元数据
  OOM 不改变文件。失败清理保持远端 handle 所有权；空 chunk 允许保留复用。
- Files 每会话 handle 256、会话数 64、全局 description 1024；原独立 inode 对象
  上限仍 256，FatFs 锁同步到该真实预算。pipe/IPC/设备等独立额度不跟随扩大。
- glibc name/attribute、DTV retirement、sleep ticket 伴随表覆盖最大显式线程预算；
  安装 `<xos/thread.h>`。共享/overlay 容量头逐字一致，SDK 清单记录同一策略。
- 内核内部任务快照拥有名字副本、按 live ordinal 扫描，避免动态回收的悬空名字。

完整 ABI、兼容、错误、所有权和预算说明见
[资源容量契约](../contracts/resource_capacity.md)。基础 metadata API 依赖 F01，
整合时保留 F01 的 kernel_stack_top direct-map 转换；sys52 的 F07 overlap 检查
使用本组 requested_limit 算出的 arena 末端，不能退回固定旧 end。

## 已运行

| 验证 | 结果 | 原始可重建输出 |
| --- | --- | --- |
| `python3 tests/task_capacity_host.py` | 6 组通过：64 进程、256 线程、128 完成记录；耗尽、失败注入、回滚、复用、legacy/arena 冲突 | `build/task_capacity_host/` |
| 同上 `--sanitize --output build/task_capacity_sanitize` | ASan/UBSan 6 组通过；每组结束 allocator 所有权账本归零 | `build/task_capacity_sanitize/` |
| `python3 tests/file_identity_host.py` | 26 Files 语义、24 identity、10 native libc integration 通过；包含 4 个容量专项检查 | `build/file_identity/`、`build/capacity_native_files.log` |
| `python3 tests/glibc_g3_files_host.py --output build/capacity_glibc_files` | 63 runtime cases + 16 真实 Files/FatFs groups 通过 | `build/capacity_glibc_files/` |
| 上项 `--sanitize --output build/capacity_glibc_files_sanitize` | ASan/UBSan 全部通过 | `build/capacity_glibc_files_sanitize/` |
| kernel wait/copyout/observation/exit-cleanup host | 原生产提取回归通过；fixed-table fixture 仅模拟该专项，不冒充动态分配测试 | `build/capacity_regressions.log` |
| `glibc_files_extra_host.py --output build/capacity_glibc_files_extra_host` | 8 真实服务整合组通过 | 对应 output 目录 |
| `glibc_terminal_host.py --output build/capacity_glibc_terminal_host` | 32 组通过 | 对应 output 目录 |
| `glibc_net2_socket_host.py --output build/capacity_glibc_net2_socket_host` | 真实 Net2 bridge/lease/timeout/malformed 回归通过 | 对应 output 目录 |
| `glibc_sleep_ticket_host.py --output build/capacity_sleep` | 普通与 ASan/UBSan 各 10 组通过，quota 使用实际 32 槽 | `build/capacity_sleep/` |
| 整个 `tasks.cpp`、guest fixture freestanding syntax，SDK manifest/header mirror，`git diff --check` | 通过 | `build/capacity_kernel_syntax.log`、`build/capacity_guest_syntax.log` |

LSan 在当前 ptrace 环境拒绝启动，最终 sanitizer 使用仓库已有 `detect_leaks=0`
配置；不声明 LSan 通过。内核所有权由 host allocator 的精确页数和零余额断言验证。
组合回归驱动最初遗漏 sleep runner 的必需 `--output`，之后按表中独立命令成功重跑；
原始错误日志保留。guest fixture 最初对 SDK 头直接启用严格 warning，已使用 system
include 处理上游头，fixture 自身保留 `-Werror -Wconversion -Wshadow`。

## 整合后原生入口

F01/F07/F09 整合后，capacity host 直接提取生产 VMA 初始化、页提交/回滚和线程
区域预留/释放函数；失败注入同时逐字段核对完整 VMA 账本恢复。新增未提交 image
reservation 的扩展 arena 冲突检查，避免退回仅探测 present PTE 的旧行为。
`python3 tests/task_capacity_host.py --output build/capacity_merge_check/task_capacity_integrated`
及同项 `--sanitize --output build/capacity_merge_check/task_capacity_integrated_sanitize`
各 7 组通过。`python3 tests/kernel_copyout_host_test.py` 的真实 allocator/PTE/COW/
copyout 回归通过：宿主 memfd 端口将 direct-map 地址转换为 identity window，
bootstrap device 操作是明确 abort 的未使用边界，非永远成功接口。初次运行依次
暴露缺失 bootstrap stub、ELF linker symbol 和 host high-half window，已修夹具；
生产内核不因这些 host 适配改语义。整合 `tasks.cpp` 按 `toolchain.py` 全套严格
freestanding flags 的 syntax 检查通过，原始日志在 `build/capacity_merge_check/`。

FatFs 的 `FF_FS_LOCK` 改用共享容量头后，offline helper 的独立源码快照也须携带
该 `.h`。`xypm_image.py` 将其字节和相对路径加入 cache key，私有 `xos/` 子目录
拒绝已有符号链接并改用新目录。`work_disk.py` 同样绑定该头，并从已读入的完整
私有快照编译，避免源码在计哈希与编译之间变化。两者不再依赖 checkout include
兜底；SDK package/release smoke、UTF-8 SDK `.h` 导出和相关 host/guest 输入清单
同步携带此依赖。`python3 tests/xypm_host_cache.py`（含真实 helper 构建）和
`python3 tests/work_disk_cache.py` 通过：验证头变化失效、编译时源码变化仍使用
旧快照、损坏 stamp 重建及 nested include symlink 不改写外部目标。另直接运行
`work_disk.host_tool()` 的真实 C++ 编译成功；`file_semantics.py`、
`file_recovery_faults.py`、`fatfs_diskio_cases.py`、`virtio_block_host.py` 的实际 host
回归均通过，日志仍在 `build/capacity_merge_check/`。本轮未执行完整 Release 打包
或 UTF-8 SDK 全量重建，未把 host cache 检查标成这些产物的资格。

最终容量复核还发现 sys9 和两个调用方遗留 768 字节缓冲。内核改为 128 字节单行
formatter，两遍遍历先计完整长度及预备输出事务，再逐行复制；短缓冲和地址失败
没有部分写入。`ps` 和 ncurses channel fixture 使用与进程预算同步的静态缓冲。
capacity host 新增实际 sys9 分支的 64 进程全内容核对、最大字段、短缓冲及地址
拒绝零写，普通与 ASan/UBSan 各 8 组通过；copyout host 新增真实跨页 COW OOM/
只读尾页/成功列表并通过，且验证父子隔离
与 allocator 余额。结果在 `build/capacity_merge_check/tasklist_capacity*`、
`tasklist_copyout.log`；kernel、supervisor 与 channel fixture 的严格 freestanding
syntax 检查通过，命令和日志保存在同目录。原生 `ps` 大列表尚未运行，
本次修复不把宿主成功写成 guest 成功。

```sh
python3 scripts/build_task_capacity_probe.py --sdk build/<base>/sdk --output build/task_capacity_probe
python3 scripts/build.py --output-dir build/task_capacity_guest --dynamic-terminal-supervisor build/task_capacity_probe
```

`<base>` 必须是包含全部整合变更、source manifest 与 SDK receipt 一致的当前系统。
独立 profile 不叠加 `*_probe`。builder/binder 新 scope 是
`explicit_task_capacity_supervisor_v1`：绑定 base system、全部 native header/CRT/
libxos/loader/libc/libm、fixture/thread-core 输入、ELF/加载布局，不伪造动态 approved roots。
已有 terminal scope 的验证规则保持原样。

guest 实际打开 48 个不同 inode，运行 12 个 spin 子进程和 31 个 TLS worker，验证
FD/线程耗尽、CLOEXEC/alias、取消/wait/join、TID 和 FD 复用；前后加载 builtin hello。
成功标志 `CAPACITY_ALL_PASS`。若采用普通容量 supervisor profile，hello 是正常构建
的 hello；独立 F04 大 LOAD / 20 MiB kernel 的证据仍单独归属其 profile。

待根代理：与 F01/F07 小块冲突整合，完整 SDK/kernel/QEMU，代码审查、完整 source
和 artifact 证据封存，最终 PR/合并。glibc 整套重建与真实 expanded pthread guest
没有由本 host 结果代替宣告完成。


## 2026-11-29 整合验收完成

最终 native 容量镜像实际通过 18 进程/49 线程、单进程 32 线程和 12 子进程并发，
48 独立文件、FD255、耗尽不截断文件、CLOEXEC 标志、别名和复用。回收后恢复为
6 进程/6 线程，reservation/results 均为 0；48 文件停机后逐一离线核对。两份
源码轮次各保留原始结果，最终包只绑定 86537d8c 的普通内核容量 profile。完整
expanded glibc/pthread guest 仍未执行，sys9 大列表的 host 资格也不冒充 guest。

最终运行源码为 `86537d8c9555dd1901fe2ca9056b9a2d1106696a`。镜像身份、公开证据、
宿主范围、失败记录和重现命令统一见[整合验收](4fa47c5e_foundation_integration_acceptance.md)。

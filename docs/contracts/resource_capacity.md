# 可扩展进程、线程与文件描述符容量

本契约覆盖 F05、F06、F08 和 F23 Files 会话容量。实现预算在共享 `xos/resource_capacity.h`，
普通 native SDK、线程 SDK、glibc SDK 的 `resource_capacity` 清单同步记录默认策略。
容量是准入上限；目录大小和运行时实际拥有的对象数是两回事。

## 存储与默认预算

| 资源 | 默认上限 | 实际存储与回收 |
| --- | ---: | --- |
| 进程，包括 building、exec 临时构造体 | 64 | 小指针目录；每个记录及 VM/fork 伴随状态使用拥有的内核页 |
| 全局线程，包括 reserved、未回收结果 | 256 | 独立稳定记录；不由进程槽号乘固定线程数计算地址 |
| 进程完成记录 | 128 | 独立拥有的页；只有 wait 消费或原有父退出路径清空后回收 |
| 旧线程 profile | 每进程 4 | 保留已有 ELF/sys52 mode 0 行为 |
| 显式线程 profile | 每进程 4–32 | sys52 mode 1；包含初始线程、预留和未回收 joinable 线程 |
| 显式高地址线程 profile | 每进程 4–128 | sys52 mode 2；主线程仍在原位，worker 使用独立高地址 arena |
| native/glibc FD 和本地 open-description | 每进程各 256 | 初始 32 槽无需分配；后续按 32 槽增长，地址不移动 |
| glibc 本地 socket 路由 | 每进程 32 | 独立于 FD 预算；`dup` 共享路由并占一个新的 FD |
| Files 会话与 handle | 64 会话，每会话 256 handle | 仍按认证 PID、会话 generation、独立 handle 检查 |
| Files open-description | 全局 1024 | 与 FD、别名数和 inode 对象数分别计费 |
| Files inode 对象/FatFs 锁 | 全局各 256 | 不同路径的独立 inode 消耗锁；同一 inode 的独立 open 共享 inode 缓存 |

构建策略宏允许进程 8–256、全局线程 32–1024、FD 32–512（32 的倍数）。
`build.py`、`build_threading_sdk.py` 和 `build_glibc_sdk.py` 提供显式
`--descriptor-capacity N`（32–512、32 的倍数），默认仍为 256。生成的
`xos/resource_profile.h` 在 kernel、Files、native/newlib/glibc 编译和 SDK 导出中
选择同一容量；清单记录实际选择并纳入构建身份。512 配置同步提供 512 个 Files
inode/FatFs 锁，不会先撞上隐藏的 256 inode 上限。共享 GNU runtime 从输入 C SDK
清单取得同一策略，不一致即拒绝。必须成套构建、部署内核、服务与 SDK。
与 F07 同时选择的 `--vma-anonymous-capacity` 和 `--vma-other-capacity` 必须
沿相同入口透传。资源 helper 的首个位置参数继续表示 FD，VMA 参数按名字传递。
共享 GNU runtime 验证完整 FD、Files、VMA 清单与已安装 profile 的字节一致，再分别用于
GNU 源码和 native PIC 私有头；两路使用同一份规范化配置。已有完整绑定的四宏或五宏头
只有在全局打开描述上限仍为 FD×4、字节与对应历史生成格式完全相同时可供共享 GNU
重建；四宏头另要求 Files 会话句柄上限等于 FD。独立打开描述预算须使用新的完整头。
静态 terminal adapter 保留安装的完整 profile。动态程序、TLS 探针和原生 launcher
分别验证 C SDK 和 native SDK 的有效配置，要求两个构建输入使用同一 Files 会话
句柄容量、全局打开描述容量和全局 inode 对象容量。各进程的 FD 和 VMA 配置可独立声明。
缺少完整策略或 profile 的旧 SDK 必须重建，不会推测成默认值。生成器本身纳入
这些构建的输入摘要，任何一项宏与 SDK 冲突时均在编译期拒绝。

三个 SDK 构建入口另支持 `--files-handle-capacity N`（32–512）。省略时 Files
每会话句柄上限沿用所选 FD 容量，包括默认 256 和原有的 512 档。
`--descriptor-capacity 256 --files-handle-capacity 288` 选择每 Files 会话 288
个句柄、每进程 256 个 FD、全局 1024 个 Files 打开描述和 256 个可同时持有的
inode/FatFs 锁。句柄仍为会话内单调增长的 32 位不透明值，复用槽位会分配新值。
Files v2 布局、认证及原 `full` 错误保持。原生装载器可用这段余量打开映像 pin，
其 Files 客户端调用直接占用会话句柄。所有句柄仍共同竞争打开描述和 inode 池。
`files-resources` 可读取所运行服务的总句柄容量和各池使用量。
三个构建入口还提供 `--files-object-capacity N`（32–512），独立选择 Files
全局 inode 对象和 FatFs 锁；省略时保持历史选择 `max(256, FD)`。例如追加
`--files-object-capacity 512` 即为 FD256、每会话句柄288、对象及锁512。
该档静态增大服务对象表和 FatFs 锁表，实际成功仍受内存、会话、句柄、打开描述及
磁盘限制。选择较小值亦可，但可能先于进程 FD 达到全局上限；所有匹配服务和 SDK
须成套构建，不能据 SDK 配置推断已有系统的运行值。

三个构建入口还支持 `--files-description-capacity N`（32–2048），通过
`XOS_FILE_DESCRIPTION_CAPACITY` 独立选择 Files 全局打开描述上限。省略时继续为
FD×4，即 FD256 对应1024、FD512对应2048；显式配置不扩大单进程 FD、每会话句柄、
inode/FatFs 锁或进程额度。2048仍是历史FD512配置的存储上界。比如 FD256、Files288
配合打开描述1280，可以让多个会话独立打开同一 inode 并越过旧1024限制。
生成 profile、系统和三种 SDK 的 `file_descriptions_system` 同时记录实际选择并纳入
构建身份。与同一服务配合的 C/native SDK 即使 FD 不同，也须显式声明相同打开描述额度。

独立 open、anonymous 和 retain_pin 各占一个全局打开描述；transfer/fork会话
别名保留原描述，另计各自Files句柄，libc dup沿用原本地描述引用规则。
槽位、引用及最后关闭/退出回收继续使用已有表和生命周期。
服务在发布 handle 及执行 O_TRUNC 前检查描述额度，失败沿用 `full`，不改文件内容、
引用或 pin。释放一个槽后其它会话可重新准入；尚存别名继续持有原描述和 inode。
观测沿用 `files-resources` 的 description used/capacity 和已有全局描述拒绝计数。

这些 Files 容量、`file_descriptions_system` 和 op33 观测绑定 Files v2 的
FAT/匿名对象池。F26 的 [op36 原生应用卷服务](application_files_service.md)
使用独立的每会话64个句柄、全局128个打开描述；本配置不扩展该池，op33也不把
其占用合计到上述Files v2计数。应用卷的容量与恢复资格继续按自身契约记录。

外部单独改编译宏不是对已安装发行包的运行时调参，也不能沿用旧资格。
Files 的独立 inode 预算、全局 64 个 pipe、每进程 16 个 native pipe 引用，以及
IPC/设备各自的预算继续存在。扩大 FD 不产生这些资源的额外授权或配额。

pipe 对象目录为 64 个稳定槽，每个对象和其 4096 字节缓冲首次创建时分配
两页连续内核元数据；页数足够但找不到连续块时也可能分配失败。这些内核页
消耗全局物理资源，不计入进程树的用户页额度。最后引用关闭时唤醒等待者并
释放。配额、槽位和分配
检查均在发布 token 前完成；资源不足返回原错误并保持输出。对象和原树预算
在创建者退出后仍由存活别名持有。16 个引用及 sys34 v1 144 字节、16 项
传输布局不变。该上限不保证物理页可用，也不扩大单进程引用预算。旧系统仍可只有 8 槽；
系统及 SDK 清单的 `resource_capacity.pipes` 与内核共用容量定义，SDK 原有
`independent_pipe_transfer` 容量字段也从该定义生成。宿主审计
`scripts/resource_capacity_audit.py` 核对这些声明并报告不一致；旧系统清单
没有该段时，将系统 pipe 容量标为未声明，仍照原规则审计其他字段。清单值是
构建声明，实际使用量、剩余额度及物理分配失败须独立观测。

`object_table` 通过 F01 的 `allocate_kernel_pages` 分配连续、清零、明确拥有的
内核元数据页；物理 token 经 `physical_pointer` 访问，按原页数释放，不进入
用户页引用表。对象原地初始化，指针和槽索引在释放前稳定。未使用的巨型 VM
事务不再按每个可能进程常驻 BSS。目录有硬界，分配失败不发布对象；进程构造
任一阶段失败会回滚伴随记录、地址空间、内核栈和线程记录。

调度、IPC 回调与完成记录使用稳定索引/身份查找，不对独立分配对象作指针差。
PID/TID 仍单调、不复用，溢出前拒绝；空槽复用不会授权旧身份。当前内核栈、
仍被 continuation 使用的对象、未回收 join 结果和活进程的主线程记录不会被
元数据回收器释放。释放仍在已有单 CPU syscall/scheduler gate 下序列化。
进程树预算继续先检查再发布，线程数量和用户页仍计入原预算；元数据物理页
消耗是真实 allocator 消耗，并受全局对象硬界限制。

内核内部任务快照复制名字，按存活记录序号遍历，不向消费者返回已释放记录中的指针。

## sys9：完整进程列表

`sys_tasklist(buffer, length)` 的现有文本格式和返回字节数保持不变，不附加 NUL。
内核用一个 128 字节行缓冲计算全部存活记录的实际输出长度，先检查调用者容量与
完整可写范围、准备所有 COW 输出页，之后才逐行复制。不存在 768 字节静默截断；
容量不足或地址范围无效仍返回 `sys_error_invalid_argument`，输出保持原样；
COW 准备 OOM 沿用 `sys_error_full`。两遍遍历处于既有单 CPU syscall 序列化区间。

合法 PID、11 字节名称及最大 u64 ticks 的最长行是 76 字节。内核栈只存一行，
supervisor `ps` 与 channel guest 调用方按 `128 * XOS_PROCESS_CAPACITY` 静态配置
输出缓冲，不在内核或用户栈上分配整张表。旧客户端仍可用原 ABI，但应处理缓冲
容量不足的现有错误，不把部分列表当成完整结果。

## sys21 mode 1：运行内核容量查询

`sys_process_stats(&snapshot, 1, 0)` 返回版本 1、64 字节的
`xos_resource_limits`；共享 C 头为 `xos/resource_limits.h`。调用前设置
`version=1`、`size=64`、`reserved=0`，其余字段是输出，不接受目标 PID。
native 使用 `sdk::query_resource_limits`；glibc 使用 `<xos/resource.h>` 的
`xos_query_resource_limits`。两个包装器均在错误时保留输出，glibc 包装器不改 errno。

查询对普通进程开放，但只返回系统进程、全局线程和完成记录的**声明上限**，以及
调用者自己的 PID、映像代次、线程准入上限、线程记录数、用户页数和状态标志。
不返回其他进程、系统剩余额度或任意目标的状态，不授予创建权限、不预留资源。
进程未启用线程时 `process_threads=1`；启用后的有效上限包含主线程、reserved
和尚待回收的结果。`flags` 的 1/2/4 分别表示已启用线程、首次 worker 预留后配置
固定、进程关闭中；位 8 表示显式 mode 2 高地址 profile。进程树累计预算仍从
sys87 mode 5 查询并继续限制准入。

该结果来自运行内核，不把独立 SDK 的编译默认值冒充当前系统值。格式、保留位、
第三参数或输出地址错误返回 `process_error_invalid`，输出保持原样；使用现有
COW copyout 预备/发布机制。sys21 mode 0 继续是 supervisor 专用的原 16 字节
`process_stats`，不改布局和权限。旧内核可能对 supervisor 忽略非零 mode，两个
包装器还校验完整响应头和非零身份，拒绝把旧 16 字节回包误认作新能力。

PID/TID 的既有单调不复用规则继续有效：槽释放后新对象得到新身份，达到有符号
64 位返回值边界后拒绝，不能绕回旧身份。新 host 检查直接复用生产查找、分配、
回收与查询分支；客体探针按查询所得上限填满实际运行进程，验证三次超限拒绝不
改变进程/完成记录/可用页、回收一个槽后的旧 PID 拒绝，以及全部退出后的精确余额。

## sys52 mode 1：显式线程预算

调用形式是 `sys_thread_profile(&request, 1, 0)`。24 字节请求为：

```cpp
struct thread_capacity_request {
    thread_header header; // version=1, size=24, reserved=0
    u32 limit;            // 4..32，含初始线程
    u32 reserved;         // 必须为0
};
```

mode 0 的 16 字节 header 和上限 4 保持不变。mode 0 不会缩小已经明确选择的
较大预算。native pthread CRT 会在 main 前启用旧 profile，因此 mode 1 可以在
**首次成功 worker reservation 之前**重新选择预算；成功预留一次以后上限固定，
即使随后 abort/join 也不能更改。重复相同选择幂等。关闭中的进程仍拒绝请求。

目标地址区为 `[0x70000000, 0x70000000 + limit * 4 MiB)`。只有选择成功才
更新 profile；旧映像占用该区时明确拒绝，不覆盖其映射。F07 整合使用统一
VMA 表检查 LOAD、guard 和未提交保留区；整合 host 也提取相同 ledger 路径。
主栈和静态 TLS 规则不变。每个 worker 选取自己的空闲 arena 序号，独立申请
TLS、栈和内核栈；失败释放已分配页，不留下可运行的半成品。

错误仍使用原命名空间：非法版本/长度/保留字段/limit 为 `process_error_invalid`，
不可调整或关闭状态为 `process_error_state`，地址错误为 `thread_error_address`，
arena 冲突为 `thread_error_unsupported`；预留时额度不足为 `process_error_resources`，
实际页分配失败为 `thread_error_memory`。旧内核拒绝非零 mode，调用者不可静默
降级后继续声称得到较大预算。

native mechanism/线程 SDK 使用 `xos::thread::configure(limit)`；glibc 安装的
`<xos/thread.h>` 提供 `xos_thread_configure(limit)`，返回原始 native 状态且不改 errno。
glibc 的 name/attribute registry、online DTV retirement 和 sleep ticket 表覆盖最大
显式 profile，避免 pthread 的伴随资源仍卡在旧 4 槽。GNU pthread/TLS 生命周期和
legacy profile 未改变；此变更不把机制 API 声明为普通单线程 libc 的线程安全承诺。

## sys52 mode 2：显式 128 线程高地址 profile

`sys_thread_profile(&request, 2, 0)` 复用上面的 24 字节 v1 请求，`limit` 为
4–128，包含主线程、reserved 和未消费的 joinable 结果。mode 0 的默认 4、
mode 1 的 4–32 和原低地址 arena 全部保留；新程序使用
`xos::thread::configure_extended(limit)` 或 glibc `<xos/thread.h>` 的
`xos_thread_configure_extended(limit)` 显式选择。旧内核拒绝未知 mode，包装器
直接返回该错误。首次 worker 成功预留前可切换；之后固定 **limit 与 arena**，
重复相同选择幂等，mode 0 不会覆盖已选配置。失败不改变之前的配置。

高地址区为 `[0x220000000000, 0x220000000000 + limit * 4 MiB)`；最大区间
512 MiB，低于 x86-64 用户 canonical 上界。它与 16–32 TiB 匿名 VM、33 TiB
设备窗口、低地址 ELF/堆/主栈/TLS 分离。目录保留 slot 0 给主线程身份，主线程
映射不移动；worker 使用 slot 1–127。若把原低区直接扩大到 128 槽，会进入原
主栈边界，所以本扩展采用独立地址选择，不放宽旧 mode 的范围。

每个 worker 仍独立拥有 TLS、不可执行栈、不可映射的 guard gap 和内核栈，
按需分配，最大栈 2 MiB、最小 64 KiB，沿用原用户页与进程树预算。高地址
user-copy 和当前 TLS pointer 安装只在该进程选中对应 arena 后接受，并继续
核对真实 PTE 权限；未分配 slot 和 guard 不因地址在 arena 内就变成可访问。
127 workers 的 TLS/guard/stack 共 381 条非匿名 VMA，受统一目录预算约束。
128 是线程准入上限，不保证所有线程同时用最大栈仍满足共享 256 MiB 用户页预算。

glibc 的 name/attribute、online DTV retirement、sleep ticket 伴随目录覆盖 128
条记录。GNU pthread 创建、join、detach、TLS/TSD 清理与名称查询继续使用真实
单调 TID，回收后旧 TID 不得访问已释放 TCB。online DTV 只从非 leaving 线程
排空，reserve/cancel/retire/drain 的所有权顺序不变。`pthread_cancel` 仍明确
返回 `ENOTSUP`；native 未启动 reservation abort、整个受控进程 cancel，以及
sleep ticket interrupt 是各自已有的独立操作，不宣称 POSIX 线程取消已实现。

`tests/task_capacity_host.py` 增加 127 workers 同时预留、high TLS/stack/guard、
超限输出保持、profile 冻结、旧 TID 拒绝、精确页/VMA 回收。真实页表
`kernel_copyout_host_test.py` 检查高地址 copyin/copyout、profile gate、guard 和
跨界拒绝。GNU name、DTV retirement 与 sleep ticket host fixtures 验证目录
满 128、耗尽和复用；DTV 与 sleep 路径同时运行 ASan/UBSan。

原生客体构建器的 `--thread-limit 128` 选择 mode 2，并在 receipt 和最终系统
binding 中记录选择。探针执行 127 个 TLS workers 的 join/detach、reservation
abort、实际 guard page fault，以及带 128 条活线程的子进程强制取消；父进程
检查终态、旧身份与精确资源回收。`tests/extended_threads_guest.py` 使用匹配
静态 GNU SDK 执行 128 pthread 的 join、detach、127 个同时 sleep ticket 中断、
TLS/TSD/name/stack 属性和 EAGAIN 原子性，并重跑旧 4 线程 guest。共享在线 GNU
128 线程组合、SMP、长时间压力和实机必须分别给出证据，不能由 host 或静态
GNU 结果推定通过。公开 host 记录见
[F06 容量证据](../reports/f06_extended_threads_host_20261129/README.md)。
首次真实客体揭示空worker页表留存后，thread teardown增加既有空页表裁剪；
只有不再含有效子项的owned用户表可释放。真实PTE检查包括共享上级表的其他
worker/image/anon映射、COW引用与guard ledger，见
[回收修复证据](../reports/f06_thread_reclaim_host_20261129/README.md)。
修复后的 [native真实客体](../reports/f06_native_threads_20261129/README.md) 与
[静态GNU128线程客体](../reports/f06_pthread_threads_20261129/README.md) 分别
绑定独立源码/SDK/镜像和运行结果；首次失败保留，未将共享在线GNU/SMP/实机
未运行范围写成通过。

## FD 增长、失败与交接

FD 槽引用本地 open-description，描述符号为完整 int，引用计数为 u32。
增长由既有表锁序列化，新增 chunk 不移动已有描述、锁或 poll/I/O lease 指针。
空 chunk 保留到进程退出用于复用；分配失败可能留下已分配但无 owner 的空 chunk，
不会发布 FD、远端 handle 或破坏现有 alias。最高合法 FD 是预算减一。

native OPEN 在发送可能含 O_TRUNC 的服务请求前预留 FD 和对象；glibc 同样先完成
本地容量检查。chunk 分配失败返回 ENOMEM；纯 FD/对象额度耗尽返回 EMFILE。
原有远端 Files 配额错误保持其原映射。close、dup2、CLOEXEC、fork/exec 的所有权
规则不变，失败不借重新打开路径恢复身份。

startup v3 沿用已有 24 字节描述项及 u32 fd/object；接收端和 loader 上限来自
同一预算，不新增 wire 布局。spawn 描述快照在堆上拥有完整对象副本，避免把扩大
后的 path/description 数组压入 128 KiB 用户栈。startup 总区仍 16 KiB，参数与描述
项共享该有限空间，超出返回现有错误。

newlib 与 glibc `sysconf(_SC_OPEN_MAX)`、glibc `getdtablesize` 和
`getrlimit(RLIMIT_NOFILE)` 使用实际 FD 表上限。glibc 补丁只把 `_SC_OPEN_MAX`
转到既有 `__getdtablesize`，保留其它 generic `sysconf` 行为；`setrlimit` 仍未
提供运行时改额。glibc overlay 中容量头与共享头保持一致，生成的 profile 明确随
安装 SDK 导出，避免独立准备 glibc 源码时漏掉系统策略依赖。

## 验证与边界

`tests/task_capacity_host.py` 提取实际 process/thread 记录、分配、回收及 sys9/52/38/40
分支，替换物理页与权限边界，验证进程 64、全局线程 256、完成记录 128 的耗尽、
中途分配失败回滚、预算拒绝、旧 profile 和 arena 冲突、TID 安全复用，并核对 64
进程的完整列表、最大字段和短缓冲零写。`kernel_copyout_host_test.py` 用真实 PTE/
COW 输出事务验证 tasklist 跨页 OOM、只读尾页和成功完整复制。它们不替代 guest。

`tests/file_identity_host.py` 与 `tests/glibc_g3_files_host.py` 都连接真实运行库、Files
和 FatFs，默认配置验证 48 个、512 配置验证 508 个不同 inode 同时 open/read/write/close、最高 FD、CLOEXEC、共享
offset、FD 耗尽后内容不变、对象增长失败先于 O_TRUNC，以及回收后复用。

`tests/f20_files_resource_observation_host.py --descriptor-capacity 256
--files-handle-capacity 288 --files-description-capacity 1280` 直接运行生产 Files 和
FatFs，跨多个会话填满1280个真实打开描述，在句柄和 inode 仍有余量时验证全局拒绝、
失败 O_TRUNC/retain_pin 的原子性、满池别名转交、单槽恢复、持有者退出及最后别名回收。
默认1024档同样保留检查。新1280配置目前只有宿主及生产目标对象编译证据，guest 未运行；
既有512 inode客体刻意保留description余量，不能替代这一新配置的客体资格。

原生入口：先构建当前整合系统 SDK，再运行 `scripts/build_task_capacity_probe.py`
生成带完整 source/SDK/ELF binding 的独立 supervisor 目录；传给已有
`build.py --dynamic-terminal-supervisor` 显式入口。该 scope 是
`explicit_task_capacity_supervisor_v1`，没有动态闭包/approved roots，也不借用 terminal
资格。默认实际运行 12 个 spin 子进程与 31 个 TLS worker，显式 128 profile
运行 127 个 worker；两者均覆盖独立文件和回收复用，末行
`CAPACITY_ALL_PASS`。最终集成 guest 证据由对应整合提交单独记录，未运行不记通过。

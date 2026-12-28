# 用户态装载、进程与SDK契约

2026-10-27。本文保留当前受限装载/运行语义，不重复早期构建步骤与待实施叙事。
架构原则见xos_plan.md；ABI登记见[全表](contracts/abi_registry.md)，源码/回执见对应主题历史。
原始E04与后续各次记录可按history/source_index.json恢复，不覆盖旧SDK或冻结报告。

## F13-C1 受控用户现场

sys128 op21独立查询v4/128字节information_frames，op22/23使用16字节对齐的
v1/768字节x86-64 frame_state读取/恢复已delivery token的GPR、FS与规范化
FXSAVE64。SDK提供available_frames，普通/线程SDK共同导出头与构建描述；旧查询
保持原长度/features。主体、全量预检、失败保留与owner唤醒见
[现场契约](contracts/mwh_context_frames.md)。实际资格由专项客体记录提供，
不从头文件或query推导Linux信号、异步capture或受控进程生命周期已完成。

## F13-C3 受控上下文异步捕获

SDK 通过 `available_interrupts` 发现 sys128 op24 的独立 v5/144 字节回执。
op25 由认证 broker 请求捕获其绑定中的完整 TID，op26 消费独立 v2/144 字节
事件。运行现场与字等待采用统一 token 和恢复接口，调度、单次等待领取、
权限及回滚见[异步捕获契约](contracts/mwh_context_interrupts.md)。

## F13-C6 受控上下文期限等待

SDK 的 `available_deadlines` 校验 sys128 op27 v6/160 字节回执。op28 消费
已交付 token 并登记绝对单调期限，到期将约定值交付目标线程。op25 中断成功
先领取时由 op26 交付 kind=3 事件。复用每线程原有等待槽，权限、旧接口
兼容性和生命周期见[期限等待契约](contracts/mwh_context_deadlines.md)。

## F13-C8 受控字更新与唤醒

SDK 使用 `available_updates` 发现 sys128 op29 的 v7/176 字节回执，
验证 v6 前缀和新增的 48 字节 update_seed、双队列上限。op30 用一个活跃
broker token 比较交换第二个字，并在成功后依次领取两个队列。token 继续可用。
旧操作不依赖该能力。失败保证、权限和兼容性见[字更新契约](contracts/mwh_word_updates.md)。

## F14-I 执行域共享页和初始 NONE

SDK 使用 `available_shared_pages` 验证 sys128 op31 的 v8/192 字节回执、
更新接口前缀、4096 字节页长、写入标志及保留位。bit8 提供专属源页的
建立、共享与释放，bit9 允许 op7 在空槽上直接发布私有 NONE 页。
旧查询及原 flags=0 的语义保持。详见[共享页契约](contracts/mwh_shared_pages.md)。

## F13-D1 受控进程快照与单次等待

SDK 通过 `available_processes` 校验 sys128 op35 的 v9/208 字节回执。
控制者用 op1 flags=2 预留空白目标，代理确认后按父进程已交付 token
调用 op36 逐批复制私有页与用户现场。成功时子进程从原系统调用返回零，
父 token 保留。op37 以真实子 PID 单次领取 48 字节 `process_status`。
预算、亲子关系、单主上下文与错误回滚见[受控进程契约](contracts/mwh_controlled_processes.md)。

## F13-D3 受控进程映像替换

SDK 通过 `available_images` 校验 sys128 op38 的 v10/224 字节回执。
控制者为零标准流的未启动目标映射新程序，用 op1 flags=4 冻结该映像。
代理确认后，使用单主上下文已交付的系统调用 token、阶段绑定与 24 字节的
`process_entry` 调用 op39。成功时原子切换映像和用户现场，保留 PID、TID
与亲子关系并消费原 token。拒绝时旧映像仍可恢复执行。阶段目标的预算、
提交和撤销条件见[映像契约](contracts/mwh_controlled_images.md)。

## F13-D4 受控进程页视图

SDK 通过 `available_process_views` 校验 sys128 op40 的 v11/240 字节回执。
控制者按受控进程契约预留空白子目标。代理确认后以父 token、子绑定和
16 字节对齐的用户栈顶调用 op41。每批至多接入 16 个现驻页，两个页表
各自持有引用。子从新栈返回零，父 token 留在代理手中，可接入 op28 等待，
在子换图或退出后由 op25 唤回。页权限、批间撤销及适用范围见
[页视图契约](contracts/mwh_controlled_process_views.md)。

## F09 设备认领扩展

`xos/device.hpp` 的 `bootstrap_claim(device_output&)` 映射 sys112 operation 12。
请求和输出尺寸沿用 device_authorization_v1。调用方无法指定设备、进程或权利。
内核认证初始 Files 服务后，按系统构建选择封存的存储实例。默认 ATA 的 Files
返回 NO_DEVICE，旧内核返回 INVALID。AArch64 virt 的初始控制台服务通过同一操作
认领 PL011 的单页 MMIO。两个服务的授权各自独立，普通进程调用返回 DENIED。
详见[授权契约](contracts/device_authorization_v1.md#10-f09-初始-files-的封存设备认领)、
[virt 串口服务](contracts/device_authorization_v1.md#virt-串口服务)及[用户态块后端](contracts/block_backend.md)。

## M2 只读 PCI 启动清单

`xos/device.hpp` 导出 `xos::device::pci_boot_entry(u64 index, device_pci_entry& out)`。
PC 原始 supervisor 可用 sys112 v1 operation 16 读取从 0 开始的条目。每条记录含本次
引导的总数、实例、PCI 标识、类别和修订号。先读索引 0，若返回 `device_no_device`
则清单为空。成功后读满首条声明的 `count`，上限 1024。枚举不创建授权或映射。
普通进程收到 `device_denied`，旧内核返回 `device_invalid`，清单不可用时返回
`device_io`。封装检查回包，失败保留调用方的 `out`。普通和线程 SDK 由
`scripts/device_manifest.py` 导出操作描述。布局与兼容规则见
[设备授权契约 §12](contracts/device_authorization_v1.md#12-pci-启动清单)，
用户态选择和启动见 [Xsh driver](usage/supervisor/driver.md)。

## 启动控制与公共等待

可选 [launch-control v1](contracts/launch_control.md) 用共享 C wire 与 sys81
双向单槽对实现 READY/ACK、后继 exec 批准及失败/取消。artifact admission 由
controller 当前策略决定；执行字节须由加载器独立验证。SDK、newlib、glibc 的
公共 wait hook 泵全部已登记 child，避免阻塞 sys20 使 READY 无人消费。旧静态
入口保持原行为；header/archive/调用方成套重建。恢复资格和限制见
[工作记录](work_log/58ab96c0_launch_control_recovery.md)。

## 当前ABI速查（0086）

共享头是数值来源；下表由`tests/abi_doc_consistency.py`核对，仅对当前说明生效。
冻结工作记录中的旧编号保留历史，不作为新程序编码依据。

| 接口 | 当前编号 |
|---|---:|
| `sys_pipe_wait` | 54 |
| `sys_stream_lease` | 80 |
| `sys_channel` | 81 |
| `sys_pio_grant` | 82 |
| `sys_irq_event` | 83 |
| `sys_process_guard` | 62 |
| `sys_random_bytes` | 63 |
| `sys_clock_realtime` | 64 |
| `sys_display` | 65 |
| `sys_display_present` | 66 |
| `sys_ipc_endpoint` | 84 |
| `sys_ipc_wait` | 85 |
| `sys_ipc_name` | 86 |
| `sys_process_cpu_time` | 89 |
| `sys_observe` | 90 |
| `clone_session` | 20 |
| `anonymous` | 21 |
| `anonymous_seal` | 22 |
| `maintenance_acquire` | 23 |
| `maintenance_release` | 24 |
| `truncate` | 25 |
| `cwd_set` | 26 |
| `cwd_get` | 27 |
| `resolve_path` | 28 |
| `read_at` | 30 |
| `write_at` | 31 |
| `remove_directory` | 32 |
| `rename_noreplace` | 45 |
| `read_pin_snapshot` | 46 |

## 谁负责什么

`src/user/loader/elf.cpp` 在 ring3 解析 ELF；`load.cpp` 负责装载策略、BSS、
栈与 argv。GCC/G++ 构建的 supervisor 同时是用户态监督终端和装载服务，
不是新增一个必须先部署的通用服务框架。

内核不解析 ELF 或文件路径，只提供按持有者检查的创建、映射、提交、取消、
等待，以及只读启动模块的字节读取。初始 supervisor 的映射由宿主构建阶段
生成可信段清单，内核按清单启动它；这条 bootstrap 例外不用于普通程序的 ELF 解析。
其余六个旧平铺任务只作为 E03 回归夹具保留，旧 NASM supervisor 已由 C++ 程序替换。

程序来源是编进只读内核镜像的启动模块目录，`images` 显示标签和字节数。
它不是文件系统，不支持打开宿主路径；宿主只负责构建/打包，运行时所有解析、
复制、映射、执行和等待都发生在 XOS 客体内。

## 支持的 ELF 子集

ELF64、little-endian、ET_EXEC、目标 machine=62（x86-64）或 183（AArch64）、版本 1，OSABI 0/3。
不因此兼容 Linux syscall 或 Linux 二进制运行环境。根据 program headers
装载，完全不靠 section 名称寻找代码/数据。

检查 ELF/PHDR 尺寸、最多 32 个 PHDR、最多 8 个非空 LOAD、文件范围与溢出、
filesz <= memsz、虚拟地址窗口、p_align 的幂与同余、页内偏移同余、段的页范围
不重叠、入口处于有实际文件字节的可执行段。非空 LOAD 必须可读，不能 W+X；
不同段共享一页也拒绝，避免合并权限产生 W+X。空 LOAD 不建立映射。

0019新增：静态PT_TLS接受有界初始化模板与零填充区；TLS布局由用户态ISA后端
完成，内核sys35默认模式为owned building子任务设置已映射的线程指针；显式模式1
允许当前线程安装自身运行库分配的指针，见[线程契约](contracts/threading.md#当前线程安装运行库线程指针)。AMD64 variant II
使用独立TLS arena和任务FS base；仅local-exec；线程profile静态TLS另见线程契约，无动态模块/DTV。模板1MiB、
对齐64KiB上限，ELF LOAD不得覆盖TLS arena；失败abort回收。功能证据见0019。

拒绝 ET_DYN、PT_INTERP、PT_DYNAMIC、可执行 GNU_STACK 和其他未知
PHDR。NULL/NOTE/PHDR/GNU_RELRO 与非执行 GNU_STACK 只作为不参与装载的元数据，
不提供动态重定位、动态TLS 或 RELRO 后续重保护。节表不参与运行时重定位。

F04 将内存、内置模块和文件源统一到静态 ELF reader，取消该路径的整镜像
128 KiB 缓冲与准入上限；仍检查 ELF 几何、地址、页数和启动数据预算。公共动态
闭包 bootstrap 与 dynamic-run 控制器的独立 128 KiB 预算见
[动态启动契约](contracts/public_dynamic_runtime_v1.md)，不由此扩充自动取消。
每程序最多65536个用户页（256MiB），当前普通栈32页/128KiB、startup4页/16KiB，
另有guard；LOAD/heap/TLS/线程arena边界按process_abi.hpp与thread_abi.hpp校验，
不沿用初版4页栈地址。当前静态 ELF 地址窗口[0x40000000,0x80000000)，保留区域不得覆盖；其他映射
与统一所有权见[VMA 契约](contracts/virtual_memory_areas.md)。
ELF 各段逐页清零，再复制实际文件字节；BSS 与段尾保持零。实际页表按 RX/R/RW+NX
建立；用户私有页与 COW 复制依各自契约管理，内核共享映射仍为 supervisor-only。

解析器接收目标 machine，用户态装载器按运行平台选择 `EM_X86_64`（62）或
`EM_AARCH64`（183）。两者使用小端静态 ELF64。入口、链接脚本和 syscall 指令分属
`src/user/arch/x86_64/` 与 `src/user/arch/aarch64/`。跨架构文件在创建子进程前
被拒绝。通用内核负责地址空间、映射权限、启动和回收，程序段的解释在用户态完成。

### XEW 的 AArch64 SDK

`make xew` 产生自己的 `build/xew_guest/sdk`。同一原生 ABI 在 Apple 后端使用
独立系统清单和启动身份。用户态程序仍由通用 ELF 装载器启动。用
`make smoke_xew` 从复制出的 SDK 构建五个程序并跨启动检查文件、线程、时钟和 VM。
其中 `command_probe.cpp` 由 macOS CLI 经 Virtio socket 导入，使用已有
`spawn_file_options` 启动。三个管道分别提供 stdin、stdout 与 stderr。默认 stdin 为 EOF。
`xew exec -i` 将宿主输入写入标准输入管道，同时排空两路输出。
[cat 示例](../tools/xew_macos/examples/cat.cpp)使用同一 SDK 单独编译，作为文件放入工作盘。
普通子进程无法枚举 agent 与 Xsh 之间的两条私有通道。它通过 Files 写入
`/xew/proof.txt`，可供下次命令导出、常驻 Xsh 接入和交互 Xsh 冷启动读回。
命令和介质位置见 [XEW 使用说明](../tools/xew_macos/README.md)。

### 在 AArch64 工作盘上运行独立程序

`sdk/` 可以整个搬到其他目录。驱动 `xos_cxx.py` 先检查 ABI、编译与链接选项、文件清单及
每个文件的摘要，再用 Clang 与 LLD 将应用、`crt0.o`、`libxos.a`、`libxos_loader.a` 和
`user.ld` 链接为静态可执行文件。入口 x0 指向启动记录，SP 按 16 字节对齐。
TLS 采用 Variant I 和 `TPIDR_EL0`。运行库按 `PT_TLS` 对齐复制初始化模板，
为每个线程清零剩余空间。系统调用使用 `svc #0`，x8 为编号，x0–x2 为参数，x0 返回结果。

以下示例从空白工作盘开始。离线操作时先退出占用这张盘的虚拟机。
`mkdir` 只在首次建立目录时运行，`import` 要求目标文件尚不存在。

```sh
make aarch64_work
make disk_aarch64
python3 build/aarch64_work/sdk/xos_cxx.py --verify
python3 build/aarch64_work/sdk/xos_cxx.py tests/fixtures/aarch64/sdk_probe.cpp -o build/aarch64_work/native.elf
python3 scripts/work_disk.py work_disk_aarch64.img mkdir /arm
python3 scripts/work_disk.py work_disk_aarch64.img import /arm/native.elf build/aarch64_work/native.elf
python3 scripts/run_aarch64.py --build-dir build/aarch64_work --work-disk work_disk_aarch64.img
```

进入 `xsh>` 后逐行执行以下命令。

```text
demo quiet
exec-file /arm/native.elf virt
cat /arm/proof.txt
sync
```

程序会检查权限、时钟、页保护、独立 TLS 和线程唤醒，打印 `ARM_SDK_PASS files=sync`
及 `ARM_SDK_FINI`。读回内容应为 `hello from native AArch64`。按 Ctrl-C 退出，
重跑最后一条宿主启动命令，先用 `cat /arm/proof.txt` 验证持久化，再次运行程序。
此 SDK 面向 freestanding C++，其静态运行库和 ABI 范围见
[virt 契约](contracts/aarch64_virt.md)和[移植计划](plans/aarch64.md)。

## 生命周期与权限

create 得到 constructing 状态的子任务和父任务私有控制句柄（当前用单调 PID
表示）。map 只可操作自己尚未提交的子任务，物理页由内核分配，调用方不能传入
任意物理地址；复制源必须是父任务可读用户内存。commit 校验 RX 入口、可写栈、
对齐和启动信息映射后才进入调度。commit 后禁止继续 map 或 abort。

装载失败调用 abort，回收已建页、所有层次页表和内核栈，不让半成品进入调度。
构造权仅授予初始 supervisor，不继承给普通 ELF 程序；名字和 PID 不能授予权限。
进程句柄按父任务身份查验，PID 不重用，溢出前拒绝创建，旧句柄不指向新资源。

wait 只能收集自己的已提交子任务，未完成则真正挂起父任务，由子任务完成唤醒。
每个子任务预留一个完成记录；默认最多 128 份未收集记录，满时拒绝创建，不淘汰旧结果。
系统默认最多 64 个任务（含构造中任务与启动夹具），真实对象按需分配和回收；
系统/SDK 预算与显式线程 profile 见[资源容量契约](contracts/resource_capacity.md)。结果只可收集一次：
`exited`（有符号 32 位退出码）、`faulted`（vector/地址/指令）、
`killed`（-9 为监督终止，-27 为 Escape 取消）。异常不会被伪装成退出码 0。

sys20 新增显式 `process_wait_any`（third bit1，first 必须为 0），与原
nonblocking bit0 组合；共享 SDK 提供 `wait_any(status, nonblocking)`。
内核直接从认证 parent 的已发布子进程完成记录选择，exec 后继续有效。
精确 PID / 任意子进程的并发等待仍唯一消费，失败 copyout 归还领取权，
最后一份记录被他人消费后唤醒剩余等待者。详细错误、building 准入和验收见
[process_wait 契约](contracts/process_wait.md)。

资源回收与结果记录分开：死任务在其他任务的内核栈上回收，完成记录保留到 wait。
创建中途失败走回滚。builder 正常退出或 fault 时，building 子任务取消；已提交子任务
交内核收养（等待父身份变为 0，原父的完成记录释放），继续使用其自身地址空间和
files 会话，退出后自动回收。独立的取消祖先关系沿最近存活祖先传递，显式 kill/cancel
仍级联取消后代；权限检查与前台 Escape 入口不扩大。收养不创建新的可 wait 句柄，
也不转交原父的设备/通道权利；所有者死亡造成的通道关闭仍按对应契约。未实现 POSIX
进程组、信号、subreaper 或自动服务重启。wait-any 增量的真实客体已验证
普通 orphan、前台取消及资源回收，证据见
[8e5c20fa 工作记录](work_log/8e5c20fa_native_wait_any.md)。

前台 `exec` / `wait` 挂起监督任务时，单独按 Escape 可终止被等待子任务并恢复
`xsh> `，所以 `exec spin` 不要求重建镜像。它是固定串口控制机制，不是 POSIX
信号或完整 TTY；不撤销程序已产生的副作用。UART 输入仍是有限轮询，取消键应
单独发送，不保证长串未读输入后的控制键及时性。Ctrl-C 仍由宿主关闭 QEMU。

## 当前startup、FD与SDK

startup v1/v2/v3按匹配profile/CRT准入；x86-64入口按对应CRT处理，不能当作Linux初始栈。
当前argc/env各64、spawn单串最多255字节、exec最多4095、总startup16KiB；底层 FD 表默认上限 256 项、按需分块增长，
Shell重定向仍限0–2。console、pipe和文件打开描述按身份/所有者继承，CLOEXEC作用于FD。
旧未知CRT的文件stdio/exec继承明确拒绝，不静默丢FD后继续运行。
SDK产物包含头、CRT、libxos/libxos_loader、newlib、user.ld与manifest/许可；线程/C++
profile另建且绑定运行库。示例及链接步骤统一见[快速开始](friend_user_program_quickstart.md)。

## 文件会话与TLS

sys_file_session=27 是 files 专属的可信会话枚举；普通程序通过 ipc_handles 获得
自己的文件端点对。任务结束清理端点，服务按真实 PID 清理文件句柄/staging。
端点 token 单调不复用。文件协议升级为 v2；细节及界限见 e08.md。
`file_session_info` 另含内核填写的 `parent_pid`（创建者）：files 只允许父进程把
句柄转移给尚未启动的子进程，调用方自报的目标 PID 不再构成授权。

2026-11-12 文件身份增量保持 v2 wire 布局及 op 1–25，追加 op26 `cwd_set`、
op27 `cwd_get`、op28 `resolve_path`。open flags 追加 bit10 `open_directory`、
bit11 `open_pin`；stat/fstat flags bit1 表示已 unlink；状态 -10/-11/-12/-13
分别为 not_directory/is_directory/not_empty/name_too_long。目录 list 可使用已有
目录句柄。`cwd_set` 使用路径、目录句柄或空名继承 cwd，flags bit0 为只初始化，
offset 为 0/self 或经 kernel parent_pid 认证且尚未初始化的子 PID。

G3 文件扩展追加 op30 `read_at`、31 `write_at`：SDK 的同名方法以 handle 和
显式 offset 操作，服务在一次请求内保持共享描述的原 position；新系统和 SDK
一起重建。op2 的可选 `list_identity` bit12 返回真实 inode 与每条 next_cursor，
旧请求保留 7 字节记录头。glibc 目录流及 pread/pwrite 使用这两个扩展，详情和
客体复跑入口见 [G3 文件契约](contracts/glibc_files_v1.md#定位读写与目录流)。

F27 Files op35 `storage_snapshot` 增加原生 `file::client::query_storage`，返回独立
v1/128-byte 块后端快照；op33/80-byte Files 资源快照保持。权限只来自 bootstrap
Files 双端点，普通客户端返回 access_denied，旧服务返回 invalid，SDK 失败时
保留原输出。该查询不触发块 I/O 或设备重启，未挂载/故障后仍可读取历史统计，
ATA 明示未观测。`files-resources` 显示它，原生和 threading SDK 的 manifest
登记 `file_storage_observation`；格式与限定范围见
[块设备观测](contracts/block_backend.md#f27-生产块设备观测)。

Files v2 op45 `file::client::rename_noreplace` 沿用 op16 双路径布局。服务在同一次
请求中检查目标并移动源对象。目标存在返回 `exists`，旧服务返回 `invalid`，调用方
须保留源和目标，禁止回退到可覆盖的 op16。原生与线程 SDK 的 `file_identity` 清单
登记 `rename_noreplace_operation=45`。详见[文件身份契约](contracts/file_identity.md#renameunlink-与原子替换)。

files 统一持有每 inode 的 FIL，独立 open 保留独立偏移；dup/fork 仍共享描述。
cwd 由服务保留目录引用，spawn 在子进程启动前委派，fork 克隆，同 PID exec 保留。
装载器显式 readonly pin 与已有可写打开互斥，冲突返回 open 阶段的 busy；普通只读
打开不再阻止写者。rename/unlink/原子替换可以改变名字，但不能改变 pin 的旧对象。
装载器对持有的 pin 使用 `read_at` 读取校验、映像回执与映射所需的准确字节，
每次读取维持独立位置。旧服务首次返回空的 `invalid` 或 `not_supported` 时，
仅为这次打开切换到原先的 seek/read。短读继续取剩余字节；过早 EOF 或无效回复
终止装载。文件仍在全部映射完成后、进程可运行前关闭。
`spawn_verified_file` 在匿名 VM 可用时把完整 SHA-256 校验的同一字节快照用于构造映像，
避免再从 FAT 拉取 LOAD/TLS 内容。快照是装载器私有的 RW+NX 页，在子进程可运行前释放。
匿名页不足时沿用同一只读 pin 的流式路径。校验、关闭 pin 或释放快照失败均禁止执行。
依赖新 cwd/目录流语义的旧静态程序需用新 SDK 重建。协议、生命周期、限额和已运行
宿主/未运行客体的边界见 [文件身份契约](contracts/file_identity.md)。

0021用户库增量：SDK v5的__cxa_thread_atexit/强exit提供单用户线程的正常TLS析构，
不改ELF装载/内核ABI；main-return/显式exit的LIFO、TLS先于global/fini已客体验证。
普通SDK的该历史资格不包括线程；线程SDK见contracts/threading.md。无动态TLS/DSO卸载。

## 用户态执行候选与诊断

新增execution.hpp及loader/command.cpp：候选检查/有序PATH搜索保留在用户态，
不看扩展名，分missing/directory/executable/not_executable/incompatible/unreadable。
最终装载仍保持同一打开文件跨校验/映射的锁定，不以预检代替最终保证。
spawn_file_diagnosed返回open/inspect/prepare/create/map/start/file_setup阶段、错误码与ELF
原因；file_setup 标识 cwd/文件句柄转交、映像读取或关闭的文件服务错误，使 libc
不把同值的 kernel/file 错误混淆。普通 spawn 与 exec 使用同一阶段化 errno 映射；
旧 SDK spawn 接口仍返回原始错误值。完整策略见xsh.md；不是任意ABI或完整脚本执行支持。

新增sys_debug_trace=36：first为0/1，second/third必须0；仅真实bootstrap supervisor
可改变正常进程生命周期日志，driver构造权不包含该权限。错误输出不受其影响。
这是增量调用，没有改动既有启动结构/调用编号或赋予普通任务新权限。

## 受限构造权委派

`sys_process_grant=28`保留旧语义：仅bootstrap supervisor可给自己的building直接
子任务一层构造权。`sys_process_delegate=37`是新的显式扩展，深度上限3；非supervisor
调用者必须自身至少有2层，只能修改自己尚未启动的直接子任务，且委派值必须
严格小于自身。委派拒绝使用独立`process_error_delegation=-10`，避免与文件服务
`not_found=-1`混淆；libc映射为EPERM。

新增`sys_boot_payload=38`：仅真实bootstrap supervisor可调用；first=offset，
second=目标用户地址，third=长度；third=0且second=0时返回payload总大小。
payload来自ISO的`DASH.ELF`，上限1 MiB，不授予普通任务；`/usr/bin/dash`已存在
时安装器不覆盖。旧syscall编号不变。

`spawn_options.delegate_spawn_depth`仍由用户态启动策略显式设置（旧轨兼容）。
SL2 起 xsh 裸命令与 dash `posix_spawn` 走共同 **inherit-create**（`sys_process_authority`
copy_from_caller），不再按 dash/make/gcc 名称授予深度；内核仍只检查调用者、
直接子任务归属、building 状态、深度与 `can_create`，不识别文件名、PATH、ELF工具身份或GCC。
历史 `xos_posix_spawn_driver/make`、`xos_execve_driver/make` 仍导出但双 Shell 已不调用。
最终客体验收覆盖旧一层兼容、无权委派回滚、dash→GCC/G++→子工具链和资源复原；
不因此声称任意进程树、fork、collect2或完整POSIX授权。

## E13-T 线程 ABI v1

本分支新增 sys38–52，保留 sys0–37、startup v1/v2、process_status 和
process_stats 的布局及进程权限含义。共享 ABI 见 `thread_abi.hpp`，具体布局、
地址保留与兼容策略见 [线程实现](implementation/threads.md)。
新 SDK 是独立 profile；旧 ELF 继续装载，若占用新线程 arena，显式 opt-in
返回 ENOTSUP，不能静默覆盖映射。用户态 ELF 策略仍在 loader，内核不解析 TLS 模板。

2026-11-25 的 sys51 显式 mode 1 增加有界清理窗口：32 字节版本 1 请求登记唯一
退出所有者、最多 30 秒的绝对单调 deadline 和非零超时状态；现存线程及 I/O 保持
运行，新线程和本进程映像替换被拒绝，最终 sys_exit 统一回收。机制 SDK 提供
`xos::thread::begin_process_cleanup`。旧 mode 0 保持，详细兼容、并发退出和失败
生命周期见 [线程契约](contracts/threading.md#有界进程清理窗口sys51-mode-1)。

## P2-1通用进程准入与文件写租约（0048实现、PR #2整合后编号）

2026-10-26当前为`sys_process_guard=62`，53仍为ISO payload，38–52线程ABI不变。
first为process_guard_action（query0/begin1/end2/rearm3），third必须0；query的
second指向16字节process_guard_info（owner_pid/worker_pid），其他动作second为0。
begin/end/rearm仅真实supervisor可用，普通应用返回denied；begin拒绝其他存活或
构造中应用（files服务除外），busy为process_error_busy=-11。屏障内仅owner能
创建一次worker；不授予构造权，不接受grant/delegate。end/rearm要求旧worker已死，
不重用PID。内核只管理生命周期与准入，不处理路径、包、数据库或journal。

合并前0048使用sys54与op20/21；PR #2整合后维护接口迁到62与23/24，
旧编号分别归pipe wait、fork会话克隆和匿名文件。旧报告保持原样，不代表当前ABI。

file v2 wire布局保持不变，追加op23 maintenance_acquire、op24 maintenance_release，
Client增加对应方法。files对每个请求读取kernel guard状态：仅指定worker可取
写租约，取租约前所有打开实例和单文件staging必须为空；普通应用不能按伪造PID取权。
屏障或租约有效时，写/有写选项的open/replace/remove/mkdir/rename/sync均要求
该worker持租约；其他只读操作可用。只有真实owner session能释放，释放前要求
打开实例和staging清空，并同步块设备。worker退出不会自动解除全局写门禁。

Xsh入口见usage/supervisor/maintenance.md，定向证据见0048。这不是新线程SDK
profile，也不是P2完整包事务；旧静态程序的已有操作布局保持，SDK/服务/内核新操作
需要对应实现。持久恢复策略留用户态xypm P2-2，当前不开放客体安装/升级/卸载。

## C1 管道等待与前台流水线

保持 sys0–53 与 startup v1/v2 布局。sys54 `sys_pipe_wait(token,0,0)` 接受本进程
pipe token 或 0–2 的有效内核 stdio route；console 返回 would_block，不睡眠。
可读为有数据/最后 writer 已关闭；可写为有空间/最后 reader 已关闭。
校验、检查、登记 blocked 在单核不可抢占内核中原子完成；允许伪唤醒，调用方
必须重试 I/O 并重新验证 token。每次 close 和数据流动唤醒等待者，slot 回收前
广播；token 单调不复用。底层 read/write 仍可短读写并返回 EAGAIN，新增 libc
在管道 EAGAIN 后阻塞重试，不把 console 的旧非阻塞语义改成 EOF。

W1 开发中扩展 sys54：对管道第三参数非零时是绝对单调纳秒截止时间，`UINT64_MAX`
为无限；就绪优先于过期，过期返回 `thread_error_timeout`。可伪唤醒，调用者必须
重试读取；单核、10ms 时钟量化。console 仍返回 would_block，普通 libc 的 EAGAIN
保持。原有内核 UART 数据通路因 C28 撤回，console IRQ 等待尚未实现；此扩展尚未
客体验收，也不提供前台独占、终端模式、多源等待、EOF 或 POSIX poll。

sys80 `sys_stream_lease` 是开发中的独占字节流读取权机制；参数、委派和回收见
[专项契约](contracts/stream_lease.md)。C28 迁移期间 claim 返回 unsupported；它不
提供用户态终端服务、终端模式或 POSIX 作业控制。未显式 claim 时旧读取行为保持。

sys81 `sys_channel` 是开发中的受控单槽 IPC 与等待机制，身份和生命周期见
[专项契约](contracts/channel.md)；当前未客体验收，不等于用户态终端服务完成。
试行 `channel_fork` 根据既有双向通道为未运行的直接 fork 子进程派生独立通道对；
它不等于对端已登记该子进程，申请失败不应提交 fork。
试行 `wait_many` 只等待调用者有参与权的至多四个通道；立即就绪返回位掩码，
事件唤醒可伪唤醒并须重查。它不是任意 fd 的 poll，尚未客体验证。
sys60 试行可显式保留调用者参与的少量空通道；不设置标志时仍关闭全部通道。
扩展 entry 的校验、故障与在途消息责任见同一契约；不是隐式保留终端会话，
单线程终端 libc 试行通过该机制交接描述符和下一个请求序号，目标须同时声明
`.xos.exec` v3 与 `.xos.tty` v1；尚未取得客体资格。

sys88 `sys_ipc_v1` 的 action、固定结构、错误和 capability feature 位由
[IPC v1 契约](contracts/ipc_v1.md)与 `ipc_v1_abi.hpp` 登记。PR #111 的三轮客体验收后，
普通/实验线程 SDK manifest 分别登记可调用接口和 guest 资格。当前还有
`bulk_grant_v1`、`grant_release_v1`、`delegation_consent_v1` 可调用，
历史资格不重绑到本次接收同意安全收紧；新组合 guest 是否运行另记。
IP5 快路径另有语义/性能探针，QEMU 测量不视为硬件性能保证。
默认 `query_features(output)` 保持旧 72 字节查询及零保留字；只有
`query_features(output, true)` 使用 query 专用 arg3 位 `0x1` 请求直切计数。
第三参数 opt-in action24（flag2）使 known/supported 为 `0x3f`；第四参数 opt-in
接收同意与局部引用释放（flag4）使其为 `0x7f`，原 flags0/1 保持 `0x1f`。
未知位及其他 action 的非零 arg3 仍拒绝。跨进程 delegation 必须先由接收方
调用 `delegation_authorize`，完成或失败后用 `delegation_finish` 取回转交回执并
撤回未消费许可；失联线程的进程级恢复入口为只读 `delegation_query`。
串行 grant 接收可用 `grant_receive_state` 保存自有 id 和待回收引用，finish 或
release 暂时失败后原状态可重试；在清理成功或显式转移引用之前须保留该对象。
缺少同意的旧调用明确返回 denied，不能把 PID 或父子关系作为授权。
非 grant holder 可用 `handle_release` 独立归还引用，grant 继续用 action24。
固定布局、并发和迁移见[接收同意契约](contracts/ipc_delegation_consent.md)。

F28 新增 sys88 action31 的 `ipc_v1::query_grant_references(handle, output)`，
只读查询当前自有 grant 的全对象 handle 引用数与 mapping 记录数（均含自身）。
独立40字节 v1 布局，无新权限或 feature/query 位；readonly holder 可查，失败
保留 output，旧内核返回 unsupported。生产者可保留原引用与树 charge，等待外部
引用退役后再 local-release；不会为查询撤销正在读页的其他客户端。
准确字段、计数和重试条件见[grant 契约](contracts/ipc_grant_release.md#holder-authenticated-reference-snapshot-f28)。

sys89 `sys_process_cpu_time(&value,0,0)` 接受 8 字节对齐、`version=1,size=72` 的
`process_cpu_time`。成功返回 0，输出本进程 user/system、已 wait 子进程累计
user/system、当前线程 user/system、独立的 monotonic elapsed 及计数转换分辨率，
单位均为纳秒。只查询调用者，不接受目标 PID。参数/地址错返回 -2，写回资源不足
返回 -5，计时源不可用返回 -19；失败不输出部分结构。普通与线程 SDK 提供
`sdk::cpu_time`，状态仍为 `implemented_unqualified`，不得把宿主测试当客体资格。
`times/_times` 的四个 CPU 字段按 `CLOCKS_PER_SEC` 转换，返回值为启动后 monotonic
ticks；`clock()` 只包含本进程 user+system；`sysconf(_SC_CLK_TCK)` 返回相同单位。
线程 SDK 的 `CLOCK_PROCESS_CPUTIME_ID`/`CLOCK_THREAD_CPUTIME_ID` 使用同一查询。

Issue #125 的线程扩展另用 sys41 mode 1 查询同进程完整 TID 的 CPU 计数，
sys44 显式 32 字节 options 提供 try/deadline join；二者的旧零参数模式与
sys89 v1 不变。普通 SDK 的 mechanism 头、独立线程 SDK 和 glibc 构建清单
同步登记 `thread_extensions`；具体 guest 资格由专项报告记录。
glibc `pthread_getcpuclockid` 返回绑定目标的私有负 clock ID，目标退出后
`clock_gettime/getres` 返回 `ESRCH`；生命周期和旧内核拒绝见
[线程契约](contracts/threading.md#有界-join-与目标线程-cpu-时钟issue-125)。
校准与暂停边界见[时间域契约](contracts/time_domains.md#cpu-执行时间-v1)。

sys90 `sys_observe(&request,&snapshot,0)` 提供版本 1 的有界只读观测；请求 48
字节、结果 120 字节，均为 8 字节对齐。process/resources 仅允许自身与直接
子进程，service 仅允许经调用者已有 generic IPC 端点观测对端身份。无全局枚举
或 supervisor 豁免。PID、镜像代次与绝对 monotonic deadline 校验不授予新的
操作权限。具体字段、错误、撤销、exec/fork 与旧 SDK 兼容边界见
[native 只读观测契约](contracts/native_observation.md)。

sys82 `sys_pio_grant` 是开发中的固定设备 PIO 授权；COM1 交接/隔离及 PC Speaker
端口范围、2.5 秒静音租约、主动 release 见[专项契约](contracts/pio_grant.md)。这两类
资源尚未客体验收，不等于 IRQ 或用户态终端资格。

AU2 音频客户端复用 sys86 命名 IPC 和普通 channel wait/send/receive；共享 wire 布局及
SDK client 分别位于 `audio_abi.hpp` 与 `audio_client.hpp`，完整版本、限额、job 状态、
授权链和失败语义见[单音服务协议](contracts/audio_service.md)。supervisor 只委派
controller 权限给服务；客户端不获 PIO，每个音符由有 2.5 秒租约的隔离 worker 执行。
worker 镜像经 `/tone_worker.img` 交接，由 supervisor 发布时算出的 SHA-256 作为服务
`argv[2]` 钉住，服务每个音符重读、验摘要后从已验证内存 spawn，无摘要即拒绝启动，
见[单音服务协议](contracts/audio_service.md)的"worker 镜像交接"一节。
代码已实现但未完成目标交叉构建和客体验收。

sys83 `sys_irq_event` 为受控 IRQ 事件、等待和确认；当前仅 IRQ4、未客体验收，
详见[专项契约](contracts/irq_event.md)。不读取设备数据，不等于 UART 驱动完成。

`spawn_options.prepare_child` 是用户态加载器的临时准备回调，在镜像、栈、TLS 映射及
文件关闭成功后（终端启动页映射另见下）、
新子进程运行前调用；不适用于 exec。回调或启动失败时加载器 abort 子进程，调用方
负责清理自己建立的通道等资源。若回调已成功授予 COM1，后续启动失败仍会隔离设备，
不保证恢复。该回调和终端控制协议尚未客体验收，不能作为稳定 SDK 资格。

终端启动试行扩展仅供显式 opt-in 的普通 spawn：目标 ELF 须包含只读 ALLOC、16 字节
`.xos.tty` 标记，magic 为 `terminal_image_abi_magic`、version=1、size=16；三个旧
stdio 均关闭，且必须提供 prepare 回调与 `terminal_send_handle`。加载器完成其余
映射和文件关闭后执行回调，回调为 building 子进程授权；非零发送 handle 放入
startup2 扩展的 flag bit16 和 reserved 字段，再映射启动页，最后启动。失败会 abort
子进程，调用方仍负责关闭创建的通道。应用用 `connect_startup` 根据内核认证的通道
信息核对句柄及双方身份；标记不授予权限。单线程 libc 初始 fd 0/1/2 可接该客户端，
其受限 fork/exec 实现与资格见 [terminal_control](contracts/terminal_control.md)。
glibc 后端接收 v2 和 v3 的 kind5 终端对象，以固定对象 lease 和会话锁处理多线程
I/O；v3 沿用真实下一请求序号。当前仅支持原始模式与有限 termios/ioctl，glibc
出站终端 spawn/exec/fork 单独推进。六次真实客体及未验项见
[e6b8c410](work_log/e6b8c410_glibc_terminal.md) 和
[glibc_terminal_v1](contracts/glibc_terminal_v1.md)。旧镜像无标记时拒绝终端启动，
不影响原有非终端启动路径。

SDK 控制台 read/write 的可选弱符号钩子供单个可执行文件自行接入用户态服务；没有
定义时直接使用旧 syscall。当前 supervisor 编入试验桥接，默认保持旧路径，不为应用
授予终端权，也不改变子进程 stdio；该钩子尚未客体验收或冻结。

sys55 `sys_process_foreground(&request,active,0)`：request 为48字节固定宽度
`process_foreground{version=1,size=48,count,reserved=0,pids[4]}`；未使用 PID 必须0。
每个 PID 必须有属于调用者的 completion，且不重复。active=1 从开始构造流水线
起登记（count=0合法），每段启动后更新；Escape 取消全组并锁存 cancelled，后续
active 更新返回 state，调用者停止构造并清理本地已启动列表。active=0/count=0
撤销登记并清锁存。它是有界前台取消机制，不是 POSIX process group/作业控制。

sys56 `sys_process_cancel(pid,0,0)` 仅接受调用者有构造权的直接、已启动子任务，
不接收任意 PID/信号；停止子任务及其后代，保留 completion 待 wait 消费。
sys20 第三个参数现接受0（阻塞）/1（完成查询）；未完成时查询返回 would_block，
libc waitpid(WNOHANG)返回0，不消费记录。其他位拒绝。
sys34 的 PID=0 分支只查询自己的 stdio route，第二参数fd、第三参数0，返回
1 console/0 pipe/负错误；libc isatty据此区分继承的pipe与console。

libc FD表锁不跨管道等待；在途 I/O pin住对象，普通 close 不中断该在途 I/O；
直接raw close唤醒后，raw等待者再次I/O必须重新验证权限。F_SETFL对未实现的
O_NONBLOCK等位明确ENOTSUP，writer F_GETFL报告O_WRONLY。未增加异步信号递送。

## 通用 IPC channel

sys84 `sys_ipc_endpoint(create, peer_pid, &channel)` 创建双向 channel；peer_pid=0 表示
调用进程的直接父进程。返回的本地
结构为 `{send, receive}`；传给 peer 的句柄顺序为 `{receive, send}`。每个方向是一个
固定 4096 字节、单条 outstanding 消息的 endpoint，发送和接收仍使用 sys4/sys5。
sys85 `sys_ipc_wait(endpoint, mode, 0)` 等待 receive 有消息或 send 可写；try 模式
分别非阻塞探测并返回 would_block。调用方在
唤醒后仍需重试 I/O。只有创建者可用 sys84 `revoke, endpoint, 0` 撤销整条 channel；
创建者或 peer 退出也会撤销并唤醒等待者。内核按绑定的 PID 检查每次操作，不相信消息
中的身份字段。直连 channel 句柄可通过应用握手传递；sys86 的 name-connect/accept
会自动把反向句柄交给注册服务。channel 句柄泄露给其他 PID 不会授予读写权。
channel 创建者可 revoke；任一参与方可 close 整个 channel。

sys84 action 4 `query_peer_budget(endpoint, &snapshot)` 通过已持有的 generic endpoint
认证对端 PID、image_generation 及全部继承预算域。SDK
`ipc_endpoint_peer_budget` 返回独立 version 1、288 字节 `ipc_peer_budget_snapshot`；
32 个域 ID 槽按稳定 ID 升序，count=0 表示未设累计预算，不能推定新根额度。
输入仅 version/size 非零；错误保留输出。旧内核返回 invalid，服务不可退化为
相信消息 PID 或只计最近域。权限、生命周期和兼容边界见
[端点契约](contracts/ipc_endpoint_lifecycle.md#对端累计预算身份)。

sys86 提供最多 8 个固定 31 字符 ASCII 服务名（`[a-z0-9._-]`）的
register/unregister/connect/accept；待 accept 队列最多保留 16 个连接。
服务进程发布名称，客户端 connect 时内核创建双向 channel 并将服务侧反向句柄自动放入
accept 队列；`ipc_name_accept()` 等待并收取 channel，`ipc_name_try_accept()` 用于轮询。
名称属于注册进程，进程退出自动注销；名称不是访问权限，channel 仍按 peer PID 校验。

Interactium 另外执行[显式桌面准入](contracts/desktop_admission.md)：受信 controller
通过既有 sys81 私用双通道、sys90 PID/image_generation 观测及 `prepare_child` 回调，
在 GUI 子进程首次 runnable 前授权。SDK 导出 `interactium_control.hpp` 和独立版本1
`interactium_control_abi.hpp`；普通窗口 wire 不变，未分配新 syscall 或 sys88 action。
`interactium-run` 只授权一个 GUI 镜像；`interactium-session` 显式给予非 GUI launcher
管理通道和原有子启动权，GUI 子进程不继承二者。普通 exec/Dash 不自动获得桌面准入。
sys84–86 的成功 exec 撤销和 sys81 控制通道的镜像代次检查共同阻止旧会话继承。

SDK 的 `interactium_client.hpp` 在 hello 时按需协商
[常驻窗口协议](contracts/mobius_multiwindow.md#resident-desktop-window-control-mu2)。
bit1 允许已准入的桌面按 PID 与镜像代次列出、管理同一会话应用的普通窗口（op25、26）。
bit2 允许应用接收并自行处理关闭请求。bit3 的 op27 在轮询自己的窗口时同时返回焦点
和最多一个输入事件。松键仍交给最初按键的窗口。旧客户端继续使用 op10。
原生客体入口为 `tests/interactium_shell_windows_guest.py`。


## C2 单线程完整复制fork

下述完整复制成本描述 eager 对照 profile；当前默认构建选择 COW，具体页引用、
保护、回滚及资格范围见[COW 契约](contracts/cow0.md)。两者使用同一 fork ABI
和当前构建的资源预算，不把旧 C2 组合资格改绑到新系统。

sys57 prepare(0,0,0)为具构造权的普通、未启用线程profile的主线程复制完整用户
页（有效RW/X）、heap、TLS/FPU、stdio/pipe引用与raw token。新PID/TID/内核栈/
文件端点/完成记录独立，child保持building，复制帧在child返回0。fork继承同一
principal的构造权限，不增加权限，独立fork depth限3。无COW，无多线程atfork。

sys58 commit(child,0,0)限源父且要求files已ACK，才允许复制帧运行；普通sys18
不能启动fork_pending。sys59 files(child,source,0/1)只允许files服务调用，每次
重新验证活源父与其building fork child；0只查询授权，1仅在克隆完后置ACK。
文件op20 clone_session保持v2 wire、以会话实际PID为源、offset为目标PID，逐
打开实例保号retain并提升目标generation高水位；不克隆staging事务。ACK失败
回滚本次引用。任意被复制Client首次call按当前PID重绑自身端点。

libc fork按prepare→有界克隆RPC重试→commit执行，失败abort；线程SDK与线程
profile明确ENOTSUP，普通无权EPERM，深度/配额/物理页不足返回真实资源错误。
进程对象上限由当前构建的 `XOS_PROCESS_CAPACITY` 决定，默认 64；用户页限仍
256 MiB。eager 对照的复制成本为全部已映射用户页、页表与内核栈。
完整SDK必须和当前头/库共同重建；旧静态工具的sys0–56与文件v2行为保留。


## C3 exec v3与匿名输入实例

sys61 exec_prepare(0,name_ptr,name_len)允许普通无构造权任务准备自己的唯一replacement
事务（重复EBUSY），保护supervisor/files，拒绝线程profile/非唯一main。stage 占用同一
`XOS_PROCESS_CAPACITY` 进程对象预算（默认 64），但不运行，无完成记录、文件会话或stdio/pipe引用，只允许父map/tls/abort，
普通start/grant/delegate/stdio不能把它变成可运行子任务。

持有或签发设备 grant 的进程须先成功 CLOSE/REVOKE；sys61 与 sys60 的共同准入
检查以既有 `process_error_busy` 拒绝仍保留的设备身份，包括 CPU 映射已撤销但
DMA/IOTLB quarantine 未完成的对象。失败发生在构造或换绑 CR3、清队列和撤销
其它句柄之前，保留原图和预算。此次修复不增加 syscall、结构字段或错误码。

sys60 exec_commit(stage,&entry,depth_mode)在同一不可抢占提交前完整验证stage所有权、
RX入口/栈/startup、源文件会话和新endpoint token配额。mode0保留构造深度，n>0
请求n-1且必须严格小于源深度。成功保留原PID/TID、父/完成记录、子任务、stdio/raw
pipe引用；切新CR3/TLS/FPU/栈，重置heap，再在新CR3下回收旧映像与stage内核栈，
直接返回新入口。原2个文件IPC slot在同PID下换新opaque token并清旧队列；服务
保留同PID打开实例，新Client获取新token，不重用旧响应命名空间。

startup v3保留v2前缀，offset152追加24字节exec extension；descriptor记录24字节，
最多32项，按object id恢复共享别名，省略CLOEXEC FD；仅余CLOEXEC的对象由新CRT
在main之前关闭。文件handle仍属于同一PID，不按路径重新打开；file/pipe/kernel
routes都保留实际打开实例与偏移。成功替换后若底层关闭I/O失败，FD表已关闭，
诊断deferred cleanup且服务重试；它不是返回旧程序的exec失败，不声称I/O故障下
所有清理已完成。缺文件/格式/旧ABI/权限/配额/映射ENOMEM等提交前失败保留旧映像
和FD表，实际场景见C3 exec专项。

完整exec要求目标ELF保留只读ALLOC `.xos.exec` PROGBITS节，16字节为
magic `0x3349424143455858`、version3、size16。当前匹配的CRT/linker/libxos共同
生成和消费它；旧静态程序不理解v3，显式exec返回ENOTSUP。普通spawn继续v1/v2
兼容旧GCC/G++/CPython；绝不以spawn+wait冒充exec。新SDK不可与旧CRT/库混搭。
execv3每参数/环境串最多4095字节；普通spawn仍255。argc/env各64、总startup16KiB。

### F23 GNU `posix_spawn` FD 容量

匹配的静态 GNU CRT 与经过批准的 shared GNU bootstrap 在只读 ELF `.xos.fd`
声明各自的启动 FD 行数、FD 槽和 open description 槽上限。GNU `posix_spawn`
读取同一启动映像上的声明。声明无效或实际所需容量超限时，在创建子进程前返回
`ENOTSUP`。
常规动态程序和已安装 TLS 程序的构建器都从绑定的 GNU C SDK 取得该容量。
只带 `.xos.exec` 的旧 v3 目标可接收至多 32 行，FD 与对象索引均须在 0..31。
旧目标的实际槽数无法从该声明确定，稀疏高位 FD 或对象也会在创建前返回
`ENOTSUP`。普通 v1/v2 标准流兼容入口保持原有条件。较大表仍受 16 KiB
startup 总额约束，参数、环境与 FD 表合计装不下时返回 `E2BIG`。

父进程只提交可继承 FD，别名共享同一个 Files 打开实例或 pipe 对象，FD 号与
状态标志随行恢复。写入、共享偏移与 EOF 继续由原对象负责。发送端保留用到的
父进程对象直到转交完成，在错误路径释放引用与启动锁。共享 GNU 路径验证同一
批准闭包，在其 bootstrap 完成 FD 恢复并发送 READY 后报告成功。

file wire v2追加op21 anonymous、op22 anonymous_seal。服务用保留8.3名字
XOS00000.TMP…XOS99999.TMP排他创建，不能覆盖碰撞文件，普通路径操作不能访问，
listing隐藏；seal不可逆地撤销共享实例写权限且保留偏移。Here-doc填充/seek0/seal
后才交stdin，正文不会卡在4KiB pipe里。最后close或退出/kill回收引用时删除，
I/O失败保留待清理实例并重试；不扫描删除崩溃遗留，无法证明跨崩溃文件所有者。
单会话16/global32打开实例等既有配额保持。普通Client也使用跨实例单调request ID，
init不重置、溢出拒绝；不宣称任意超时/迟到事务的完整重放或恢复。

C3收口另补小pipe write原子性：当前SDK对<=4096字节的pipe write等待完整空间，
不能以可用的少量字节短写后和另一writer交错。sys54的second新增writer最小空间
1..4096（0保留旧any-space语义），read仍必须0，第三参数0；检查/入睡仍原子。
继承stdio的pipe不再错误套console的256字节上限，console仍限单次256；大于4096
的write仍允许短写。新SDK与支持该readiness扩展的内核共同使用，旧有效second0
调用保持兼容；不承诺writer公平性、信号SIGPIPE或完整POSIX。

为保留原raw sys11/32的短写ABI，小写原子性采用handle bit63显式opt-in；无flag
完全保留原非阻塞短写行为，旧C1等待者second0不会因语义改变忙重试。当前newlib
对pipe小write自动置flag并以sys54 minimum等待，console不置flag；带flag大于4096
明确EINVAL，非flag大write仍可短写。SDK header/manifest公开该位与matching需求。

普通spawn若继承files服务stdio，同样要求目标声明当前CRT能力。冻结的旧GNU版本
不仅不懂v3，也不识别B2 file_handles；此前会忽略继承信息，stdout写失败但工具仍可返回0（本次实际导出为空）。现在
未知/旧目标的文件stdio继承明确ENOTSUP，不以path重开冒充共享实例；旧console
启动及实测native编译保留，阻塞pipe/文件stdio完整保证限匹配的当前SDK。旧B2
无能力标记的二进制需要用新SDK重建；xypm旧profile也须独立登记/迁移，不能推断
它能接受新继承形式。这是显式ABI admission，不能声称所有旧静态stdio都兼容。

## 0052：B1 系统熵服务

共享 process ABI 新增`sys_random_bytes=63`（避免占用38–52线程ABI及54–61 Dash扩展）。
参数为RDI用户可写缓冲区、RSI长度、RDX保留为0；长度上限256。返回0表示完整填充，
`-14`为无效用户地址、`-22`为长度/参数错误、`-38`为CPU不支持RDRAND、`-5`为
硬件在有限重试内未返回有效字。内核先把完整请求暂存于内核缓冲，成功后一次复制，
硬件失败不向应用交付部分输出。

x86-64仅在CPUID.1:ECX[30]置位后执行RDRAND，每64位最多尝试10次并检查CF。newlib
`getentropy()`最多256字节并映射为真实errno；不支持RDRAND时返回ENOSYS，反复硬件
失败返回EIO。当前BIOS/QEMU启动器默认使用`qemu64,+rdrand`；显式的`qemu64`仍用于
无特性场景验收。QEMU未传入固定随机种子/record-replay配置。系统信任CPU或hypervisor
提供的RDRAND质量；没有RDSEED或virtio-rng后备，故不承诺恶意hypervisor或确定性录制
环境中的不可预测性。

## E14 display ABI v1（2026-10-26）

sys65=display控制/认证channel/等待，sys66=服务角色对已接收request的批量呈现。
共享布局在display_abi.hpp、SDK在display_client.hpp，完整权限/所有权/错误/等待
见[display_backend.md](implementation/display.md)。0059整合保留sys0–64（含熵63/墙钟64）、ELF/startup/thread/file布局
保持不变；新模块追加目录，不改变原image ID。boot_info v1仍64字节，v2为112
字节，保留reserved的ISO payload语义。旧内核不能消费新v2引导器。

## MU4 会话文本剪贴板

原生客户端在 Interactium hello 申请 bit4。只有同一受管桌面的普通应用窗口
能在收到对应的 Ctrl+C 或 Ctrl+V 按下事件后，使用其序号调用
`write_clipboard` 或 `read_clipboard`。操作 28 逐片写入，末片验证并一次发布。
操作 29 逐片读取，调用方检查各次回复的总长和最终 UTF-8。两者传入同一操作的
绝对期限。切焦点、下一次按下、输入丢失或到期后须重新取得事件。源应用退出
保留已提交文本，桌面退出即清空。详见[传输与资格](contracts/mobius_clipboard.md)。

## MU6 会话外观

Interactium 原生客户端同时协商 bit3 和 bit5。具有 bit1 的桌面用自己的桌面
窗口调用 `publish_appearance`。同一启动者的应用对自己的窗口调用
`input_appearance`，一次收到焦点、至多一条输入和最新配色快照。零代次表示
当前没有可用配色，旧版 `input_state` 保留 56 字节回复。见[设置契约](contracts/mobius_appearance.md)。

## N2 原生网络服务 SDK（2026-11-25）

普通/线程SDK均导出`xos/net_service_abi.hpp`和`xos/net_service_client.hpp`。
会话客户端必须提供可信启动者给出的实际服务PID；核验双向IPC peer后才发送请求。
version=2的连接句柄独立于POSIX fd，短消息负载最多1024字节，没有newlib内部类型或
bulk grant依赖。默认net-start进入服务持有lwIP的多会话模式，旧raw探针显式选择
`net-start 41 raw`。完整布局、权限、错误、兼容及未验收项见
[网络服务v2契约](contracts/net_service_v2.md)。

构建本身不下载依赖：设置`XOS_LWIP_SOURCE_ARCHIVE`为
`src/ports/lwip/source_lock.json`锁定的归档。开启/关闭状态与归档hash参与build_id，
开启时产出`net_lwip_inputs.json`并随系统manifest绑定。未提供归档时v2服务明确不可用，
独立ARP和可信raw诊断仍可使用。新SDK/镜像须重新构建，guest资格待补。

## VM3 匿名内存与 SDK（恢复中）

`xos/vm_abi.hpp` 定义版本 1 的 `sys_vm` 请求布局，`xos/vm.hpp` 提供当前进程的
匿名保留和页面操作封装。普通与线程 SDK 的 `vm_extensions.status` 在完整
V1–V7 验收之前均为 `implemented_unqualified`；这不是已认证的公共能力。

F07 的 `vm_capacity` 显式使用 sys67 op6 查询运行内核的分类限额、fragment 数与
逻辑保留/提交字节；glibc 安装的 `<xos/vm.h>` 提供等价 `xos_vm_capacity`。输出为
独立128字节版本化记录，旧 op0 与64字节请求不变；旧内核返回 invalid。系统与
各 SDK 构建器以 `--vma-anonymous-capacity` / `--vma-other-capacity` 选择32–4096，
默认仍256/512；生成header与resource_capacity清单绑定实际策略。详见
[统一VMA容量与输出契约](contracts/virtual_memory_areas.md)。

libc 当前仅实现 `MAP_PRIVATE | MAP_ANONYMOUS` 的 `PROT_NONE` 保留；后续可用
`mprotect` 在保留区内提交或改变保护，`munmap` 解除匿名映射。文件映射、共享映射、
覆盖式 `MAP_FIXED` 和原子带权限 `mmap` 不在当前子集中。单线程普通运行时的
fork 使用独立物理页复制；线程运行时仍不支持 fork/exec。详细错误与限制见
[匿名 VM 契约](contracts/anonymous_vm.md)，恢复和验收状态见
[VM3 工作记录](work_log/58b24599_vm3_lifecycle_sdk.md)。

原生 `sdk::vm_map_pager`、`vm_map_pager_shared` 和 `vm_map_pager_private` 的消费者
可使用有界线程；已有映射后启用线程、已有线程后建立映射都按实际线程和 pending-call
容量准入。在线消费者最多 8 个线程，提供者保持单线程。SDK 薄封装及 wire 不变；旧
内核的 denied/unsupported 直接返回，调用方须协调 mapping 对象的建立、观测与解除。
这项原生机制不增加 libc `mmap` 范围，也不赋予普通单线程 libc 线程安全资格。
[消费者生命周期](contracts/file_pager_v1.md) ·
[F22 多线程验证](work_log/1dde9c17_f22_threaded_pager_consumers.md)

## 原生动态元数据准入组件（2026-11-27）

`<xos/dynamic_abi.hpp>` 与 `<xos/dynamic.hpp>` 登记并解码只读 native identity note、
有界 generation 及受信单线程启动者内的易失 activate/capture/revoke/rollback。
实现随 native `libxos_loader.a` 提供，完整身份、错误、权限与版本边界见
[dynamic_admission_v1](contracts/dynamic_admission_v1.md)。本组件不修改公开
spawn/exec 的静态 ELF 限制，也不把元数据检查成功当作 runtime-ready。

原生 D1 `map_verified_image` 在经校验的 RW LOAD 中对完整 BSS 页使用 sys67 op7。
带文件内容的页、段起止的非整页部分和其他权限段立即提交。按整个 LOAD 做准入，
访问权限、RELRO 与失败后整段释放沿用映射契约。较旧的内核拒绝 op7 时走原有
提交路径。GNU rtld 的按需加载另行验收。
[新旧内核驻留与释放对照](work_log/9e08a4d2_f22_native_d1_bss.md)

## P1-C 持久 catalog 与动态 capsule v3

公共 native SDK 增加 catalog_abi.hpp 与 dynamic::install_anchored。受信控制器
把实际认证的 daemon、realm 和 named service 绑定到只读 capsule v3；每次
spawn/exec admission 重新查询 PCQ1，核对自身、current 和目标根。普通易失
install 的空 binding 保持旧功能边界。PPR1 追加 publisher_checkpoint=12 和
registrar-only activate_generation=13，原操作与帧大小不变，不新增 syscall。
SDK archive、bootstrap、共享 GNU libc/rtld 必须成套重建并核对 v3 native ABI。
字段、撤销模型、fork/exec 传播与资格范围见
[Pumpkin catalog authority](contracts/pumpkin_catalog_authority.md)。

## N3 原生网络便利API（2026-11-25）

SDK自动携带`<xos/net_transport.hpp>`，兼容C++17，提供PID固定的connect、TCP/UDP
open、TCP短read/write、UDP原子send_datagram/receive_datagram、有序close与cancel。
每次调用传绝对单调deadline；同一事务沿用一个总期限。空UDP与TCP EOF使用不同方法
区分，UDP容量不足通过required报告并保留报文。此API不引入socket、errno或libc私有类型。
HTTP库位于`src/ports/browser_http/transport.*`，通过原生TCP完成数字IPv4 GET；调用方
提供已认证client、固定缓冲区和总期限，成功取得状态、精确body及最终URL。重定向限制
在同一地址/端口，最多5次；浏览器可用0次并实施自身总请求/字节预算。详见
[网络契约](contracts/net_service_v2.md)及[N3记录](work_log/e8f504b1_n3_native_tcp_udp_and_http_clients.md)。

`build_net_transport_probe.py`要求网络头与匹配SDK相同，使用原生crt0、libxos及标准
整数/尺寸头链接，不链接libc。不能把该探针作为dash的exec替换目标；脚本走普通spawn。
`net_transport_guest.py`补验新镜像/SDK的HTTP/UDP随机挑战，所有既有报告保留原资格。

## P1-B 进程树额度与控制器观察

导出 `<xos/process_budget_abi.hpp>`，通过 sys87 显式 modes 4/5 设置累计六维
树预算和查询资源归因。父控制器可在 `spawn_options.prepare_child` 中安装子域，
自身也可在产生后代前缩小预算。fork/spawn 保留全部祖先域，exec 保留同一域；
异步准备和仍存活的跨进程对象别名都不提前归还额度。现有进程创建权限独立保持。

`dynamic::inspect_controller` 返回版本 1/72-byte 的只读快照，公开首次 Files
不确定操作、deadline、token、隔离原因与所属 PID；不能清除隔离或重放副作用。
线程竞争返回即时 `error::state`，失败不覆盖观察输出。完整权限、计费单位、
失败语义和验证范围见 [P1-B 契约](contracts/process_tree_budget.md)。

## Net2 socket extension revision 2

新 SDK 通过 capabilities request flags=1 显式询问 revision 2；flags=0 保持原
revision 1。op19 将只读 readiness grant 委派给当前认证 session，op20 实施 TCP
读方向关闭。对应 libc 支持非阻塞 connect、SO_ERROR、SHUT_RD/RDWR 与保留原
open-description 的 poll；即时负快照必须在本次调用期间采样，否则返回 EAGAIN。
共享页生命周期、freshness、deadline 与回滚见
[readiness page 契约](contracts/net_readiness_pages.md)。SDK manifest 单独记录
接口可用性，目标资格仍由同版本镜像、SDK 和实际 peer 的专项证据确立。

## Dynamic terminal composition

The native SDK's explicit `channel_open_extended` selects sys81 action 7 and
the six-channel owner bound; ordinary creation keeps four. Dynamic terminal
startup can combine a fresh actor session with a v3 FD snapshot. Its later
replacement authenticates and preserves the terminal pair and independent
READY/ACK pair through the existing four-channel sys60 entry. The complete
ownership, compatibility and qualification boundary is in
[dynamic_terminal_controller.md](contracts/dynamic_terminal_controller.md).

## 运行内核的容量查询

`sdk::query_resource_limits` 与 glibc `<xos/resource.h>` 的
`xos_query_resource_limits` 通过 sys21 mode 1 读取运行内核的资源上限及自身
PID/映像代次/页和线程用量。它不扩大授权，也不能替代进程树和服务预算检查。
64 字节请求/回包、旧内核识别和失败保持输出规则见
[容量契约](contracts/resource_capacity.md#sys21-mode-1运行内核容量查询)。

## F26 原生应用卷 client

`<xos/application_file.hpp>` 的 `application_file::client` 通过 Files op36
访问独立应用卷，支持 64 位定位、持久文件身份与内容代次、打开引用、原子替换、
权限及显式恢复。request/response 内层 version1，布局各3760字节，单次数据3600字节。

客户端复用现有 Files 会话锁和绝对期限；一个调用只发送一次修改，不自动重试未知结果。
bootstrap 向内核验证的直接子进程显式 grant，普通会话默认无权访问。
权限或挂载变化撤销旧句柄；持久 UUID 与对象 ID 可以重新核对。
`identity()` 返回最近一次已校验响应的卷 UUID 和挂载代次。失败响应不授予身份或句柄。

未启用应用区的旧服务返回 not_supported，SDK 返回 transport_error 并通过
transport_result() 保留外层原因。此接口不改变既有 FAT POSIX 描述符或 syscall。
原生 client 使用较大内嵌帧，宜静态或堆上分配；本组不引入 newlib 私有类型。

Xshell 的 `app-files help` 显示可直接操作的命令。用
`scripts/make_application_work_disk.py` 显式创建新盘后，以输出的 start/blocks
构建封存应用区。详细授权、格式、容量与恢复边界见
[应用卷 Files 服务](contracts/application_files_service.md)。

## F27 存储恢复 SDK

F27 Files op44 `storage_recover` 和 SDK `file::client::recover_storage()` 为明确管理入口，
只有同时匹配 bootstrap 两个端点的内核认证会话可用。必须携带
`storage_recovery_invalidate_handles`，否则在副作用前拒绝。只恢复故障或未挂载的
现代块后端；驱动未失败且 FAT 或应用卷任一健康时返回 busy。旧应用卷会话授权、
打开描述，以及 FAT 句柄、目录引用、缓存、替换暂存与维护写入者
在 reset 前撤销，句柄／inode 高水位保持；不 flush 或重放旧不确定写入。
reset/close 确认、fresh claim 及所有配置消费者的重新挂载／恢复全部成功才返回 ok。
start=0 的整盘应用卷跳过 FAT，可使用 4096 字节 NVMe；FAT 前缀仍要求 512 字节。
任何中途失败保持离线；ATA、独立 private-slot broker profile 显式 not_supported。
旧服务对 op44 返回 invalid，不尝试回退到 sync 或普通 open。`files-recover` 是真实
原生监督消费者；它不替代包维护恢复策略，也不清除其 persistent recovery gate。

F27 追加 storage_snapshot 的 backend=3 表示用户态 NVMe。128 字节版本和计数语义保持，
新 SDK 按与 Virtio 相同的已知字段与计数约束校验；旧 SDK 对未知 kind 返回 io 并保持
调用者输出，普通文件 wire 不变。op44 也接纳明确选择的 NVMe 后端，依旧要求完整
停止证据、新 grant 与挂载恢复。

## F25 原生混合等待 SDK

`<xos/mixed_wait.hpp>` 的 `mixed_wait::context` 将现有 sys88 endpoint readiness、
应用 notification、单次单调绝对 timer 和显式 wait-ID 取消组合为同一次等待；不新增 syscall 或 wire
布局。实现随普通／线程 `libxos.a` 及 glibc native support 的 `libxos_terminal.a`
构建。业务 IPC 消息仍由正常 receive/reply 处理；notification 的已消费 bits
缓存在每注册有界槽，取消／超时／输出不足不丢失，交付或显式 discard 后才能移除。
最多七个应用来源，输出不足保留事件，关闭／槽位复用不重定向旧注册。
新调用方须使用匹配头与 archive；旧 SDK 调用行为不变。契约、实际消费者和当前
宿主／未运行客体边界见 [mixed_wait_native](contracts/mixed_wait_native.md)。

`add_device_irq` 以原 sys112 非消费 query 组合设备 IRQ，交付后由调用方清除设备
原因并显式 `acknowledge_device_irq`；这两个方法返回原 device 错误。
glibc native support 另提供 `<xos/mixed_wait_fd.hpp>` 的 `add_descriptor`，绑定真实
open-description lease，返回负 libc errno。所有等待失败由 `result.domain` 和
`registration` 区分原错误域／来源；FD 争用或过期负快照不冒充 empty。
有 FD／device 时用至多 1ms 的绝对 probe 间隔并保留原 deadline；详见
[adapter 契约](contracts/mixed_wait_adapters.md)。无新增 wire ABI；普通 native
archive 不提供 glibc descriptor 函数，也不引入其私有 libc 结构。

`add_irq_event` 另观察已有 sys83 COM1 token，事件保留实际 IRQ sequence；返回
原 process/thread 错误域。它不 ACK 或关闭借用 token；真实 terminal 接收线程
已经使用此路径与显式 shutdown cancellation，FIFO／ACK 仍由 UART driver 完成。

`add_descriptor` 现支持已授权终端 `POLLIN`：复用 terminal-v2 operation15，
try-send/try-receive 不阻塞，pending sequence 留在 client，取消／超时／输出不足
不丢弃或重放。每轮 query epoch 防止旧负回复成为本轮 empty；普通 I/O 与
fork/exec 序号交接先同步旧回复。新增 `terminal::probe_readable` 和
`terminal::settle_readiness` 只改变本地 C++ SDK 表面，client/context 须随 archive
重建；未改变终端 wire、syscall、权限或原 libc select/poll 支持范围。

## F11 execution_domain v1

SDK新增`xos/execution_domain.hpp`与共享wire头；先`available(info)`验证sys128。
普通native launcher使用既有`spawn_options.prepare_child`绑定building目标，独立
native broker确认后开始目标；ELF仍由用户态loader解析。broker receive/copy/complete
仅持有效binding/token调用。操作布局、撤销、期限及错误见
[执行域契约](contracts/mwh_execution_domain.md)。旧profile继续为单线程低用户窗口
驻留页、只变更RAX的恢复及整组终止。F12经`available_extended`发现受控页与TLS。
F13-A经`available_contexts`独立查询v2/96字节回复后，显式bind flags=1及length额度，
用40字节seed prepare/start/abort新上下文、用context_finish结束token所属线程。
新上下文继承源保存现场及FPU，显式替换RSP/FS/RAX；Linux栈/TLS页由broker管理。
旧query64、request96及event128保持；SDK manifest只记录布局和额度，实际客体资格见
[上下文契约](contracts/mwh_execution_contexts.md)，Linux clone/futex继续由后续消费者实现。

F13-B `available_waits`独立查询v3/112字节回复；旧`available_contexts`仍为v2/96及
原features7。`context_park`读取64字节wait_seed，原子比较u32并消费源token；
成功后目标真正阻塞，wake/timeout/映射失效通过seed选择的不透明值恢复。等待有独立
绝对期限，使用u64_max表达无限。`word_atomic`提供load/exchange/CAS，返回旧u32；
`context_wake`返回真实唤醒数。`wait_activity`阻塞指定broker直到该binding有未交付
陷入、撤销或deadline；不消费事件。权限、驻留页限制、旧内核拒绝与生命周期见
[字等待契约](contracts/mwh_context_waits.md)，不能从此推导Linux pthread资格。

## Net2 socket extension revision 3

F28 增加显式 capabilities flags=2/revision=3 和 bit4/open_endpoint=21；
原 revision 1/2 协商与 64 字节报头保持。24 字节 endpoint 使用 family 4/6、
网络序地址字节和主机序端口；原生 SDK open 重载与 glibc AF_INET6 connect 共用
原会话、deadline 和 handle 生命周期。具体配置与范围见
[双栈契约](contracts/net_service_v2.md#f28-双栈-endpoint-扩展)。

F28 原生 `net2::session_client::link_status` / `net2::client::link_status` 通过
可选 operation22 返回严格 32-byte 静态链路快照；旧服务与 DHCP profile 返回
unsupported，失败保留输出。应用在新 ready epoch 后显式重连并重开，不重放
旧连接或请求。readonly readiness 页退休仍保留原树额度，直到真实外部引用
消失并成功释放。[恢复契约](contracts/network_link_recovery.md)。

<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XEW Apple Virtualization guest profile v1

常驻命令、标准输入和 Xsh 终端接入已通过。Apple Silicon 上已实测 EFI、Xsh 双向控制台、独立 SDK 程序、
文件交换、进程返回和工作盘冷启动读回。[复现入口](../../tools/xew_macos/README.md) ·
[控制台](../reports/xew_apple_vz/README.md) · [命令](../reports/xew_agent/README.md) ·
[常驻实例](../reports/xew_resident/README.md) · [独立包](../reports/xew_package/README.md) ·
[常驻终端](../reports/xew_console/README.md) · [标准输入](../reports/xew_stdin/README.md)

XEW 表示 **XOS Everywhere**。`xew` 是 macOS 宿主侧命令和服务名称。
本契约只定义 Apple Silicon macOS 宿主上的 AArch64 XOS guest。Intel Mac、x86-64
macOS guest、QEMU 产品后端和 Hyper-V backend 不属于本契约。

## 1. 产品边界

XEW 的产品后端是 Apple `Virtualization.framework`。宿主服务负责实例生命周期、
EFI 变量、磁盘、控制台和 guest agent。XOS 内核不依赖 Apple API。

宿主接口是产品接口，不是 XOS syscall ABI。guest 侧继续使用现有 AArch64 ABI、
设备授权和用户态服务边界。需要新 syscall 时，另按 ABI 登记流程处理。

## 2. profile 身份

| 字段 | 固定值 |
|---|---|
| profile | `apple_vz_aarch64_v1` |
| isa | `aarch64` |
| endian | little-endian |
| boot | `VZEFIBootLoader` |
| initial_cpu_count | 1–16，默认取宿主活动处理器数、VZ 上限和 16 的最小值 |
| initial_memory | 512–49152 MiB，默认宿主物理内存的 1/4，按 64 MiB 向下取整，受物理容量和 VZ 上限约束 |
| console | Virtio console，双向 |
| storage | Virtio block，单个可写工作盘 |
| network | v1 禁用 |
| guest_agent | 命令与常驻启动使用 Virtio socket，Xsh 字节走 Virtio console |

该 profile 不复用 `aarch64_virt` 的 QEMU `virt-10.0`、GICv2、PL011 或固定 PCI
BDF 假设。现有 QEMU virt 仍保留自己的 profile 和资格记录。

## 3. 宿主实例配置

宿主配置使用版本化记录。路径字段必须是宿主侧解析后的绝对路径，实例服务不得接受
符号链接作为 EFI、变量存储或工作盘的最终对象。

```text
xew_instance_config_v1 {
    u32 version;                 // 1
    u32 size;                    // exact serialized size
    string profile;              // apple_vz_aarch64_v1
    path efi_system_partition;   // regular file, read-only to guest
    path efi_variable_store;    // per-instance, private, writable
    path machine_identifier;    // per-instance VZGenericMachineIdentifier bytes
    path work_disk;              // regular file, writable, distinct from ESP
    u32 memory_mib;              // 512..49152, multiples of 64
    u32 cpu_count;               // 1..16
    u32 flags;                   // 0 in v1
    u32 reserved;
}
```

以上是目标配置的逻辑字段。当前 CLI 以固定 profile 和四个路径传入，
通过 `XEW_CPUS` 和 `XEW_MEMORY_MIB` 覆盖默认资源配置。非法值在启动前返回
`invalid_config`。配置按 VM 代生效，常驻期间的客户端环境不改变正在运行的机器。
使用初版单核 EFI 时，显式设置 `XEW_CPUS=1 XEW_MEMORY_MIB=512`。
默认实例先在同级私有目录中创建，整组齐备后独占改名。
相同机器标识文件通过非阻塞锁串行运行。VZ 自行管理镜像和 EFI 变量的锁。
配置校验在创建 `VZVirtualMachine` 前完成。失败不创建运行中的实例，不格式化工作盘，
也不替换已有 EFI variable store。

## 4. 宿主 backend 接口

下列接口描述目标服务。Swift CLI 已实现配置、实例初始化、启动、控制台、命令会话、同步停止和强停。
常驻实例支持后台与前台启动、终端接入与断开、状态查询、暂停、恢复、停机和退出记录。
宿主接口由 Swift 实现，错误分类独立于 Foundation 异常字符串。

```text
validate_config(config) -> validation_result
create_instance(config) -> instance_id
start(instance_id) -> state
pause(instance_id) -> state
resume(instance_id) -> state
stop(instance_id, mode) -> state
connect_console(instance_id) -> console_handle
open_agent(instance_id) -> agent_handle
query_state(instance_id) -> instance_state
query_exit(instance_id) -> exit_record
```

`mode` 只有 `graceful` 和 `force`。`graceful` 等待 guest agent 的关闭回执，
guest agent 不可用时返回真实的 `agent_unavailable` 或 `timeout`。`force` 结束
`VZVirtualMachine`，并把介质状态标记为未经过 guest sync。宿主不得把强制停止伪装成
正常关机。

实例状态为：

```text
absent → configured → starting → running
running ↔ paused
running → stopping → stopped
starting/running/paused/stopping → failed
```

状态转移必须串行化。重复 `start`、并发 `stop`、已失效实例句柄和旧 generation
请求返回状态错误或 stale，不得操作后来复用的实例。

## 5. Apple Virtualization.framework 映射

| XEW 对象 | Apple API |
|---|---|
| VM configuration | `VZVirtualMachineConfiguration` |
| EFI boot | `VZEFIBootLoader` |
| EFI variables | `VZEFIVariableStore` |
| machine identity | `VZGenericMachineIdentifier.dataRepresentation` |
| work disk | `VZDiskImageStorageDeviceAttachment` + `VZVirtioBlockDeviceConfiguration` |
| bidirectional console | `VZVirtioConsoleDeviceSerialPortConfiguration` + `VZFileHandleSerialPortAttachment` |
| agent | `VZVirtioSocketDeviceConfiguration`、`VZVirtioSocketListener`、`VZVirtioSocketConnection` |
| lifecycle | `VZVirtualMachine.start`, `pause`, `resume`, `stop` |

宿主必须将 ESP 配置为只读，将工作盘配置为可写，并保证两个镜像是不同的 regular file。
Apple framework 报告的设备创建、启动、暂停和恢复错误要映射到稳定的 XEW 错误码。

## 6. 控制台接口

控制台是原始双向字节流。XEW 宿主不解释 ANSI、shell 命令、UTF-8 或终端尺寸。
终端语义留在 XOS 的 console service 和 `xsh`。

```text
connect_console(instance_id) -> console_handle
console_read(handle, buffer, deadline) -> bytes / closed / timeout
console_write(handle, bytes, deadline) -> bytes / closed / timeout
console_close(handle) -> ok
```

Apple profile 通过 `configuration.serialPorts` 配置一个单端口 Virtio console。
不协商 MULTIPORT。stdin 为 TTY 时，Ctrl-] 在独占模式强停 VM，在[常驻模式](#15-常驻控制台)断开终端。
其余控制键交给 XOS。
管道模式透明转发，宿主生命周期日志单独写入 stderr。
现有 AArch64 PL011 诊断服务只属于 QEMU virt
profile。Apple 的 EL0 驱动使用 VERSION_1、两条 split queue 和轮询。
每个方向只允许一个在途缓冲区，短写保留余量。驱动退出后内核关闭反向流并回收授权。
宿主只能直接观察 VM 生命周期，控制台驱动单独退出尚无跨端关闭通知。

## 7. guest agent 接口

guest agent 是 XOS 用户态服务。它不增加 Apple 专用 syscall，也不让宿主直接访问
guest 内核对象。

传输抽象为 `agent_channel_v1`，由 Apple 的 Virtio socket 承载。每个连接绑定当前 VM。

每条消息使用 32 字节小端头：

| 偏移 | 类型 | 字段 |
|---:|---|---|
| 0 | u32 | magic=`0x31574558` (`XEW1`) |
| 4 | u32 | version=1 |
| 8 | u32 | message_type |
| 12 | u32 | flags，v1 必须为 0 |
| 16 | u64 | request_id，单调且不回绕 |
| 24 | u64 | payload_bytes，最大 65536 |

v1 消息类型：

| 值 | 名称 | 作用 |
|---:|---|---|
| 1 | `ping` | 通道和 guest agent 存活检查 |
| 2 | `query` | profile、版本和能力查询 |
| 3 | `exec` | 启动一个用户态程序并返回退出码 |
| 4 | `import` | 将有限文件内容写入 guest 文件服务 |
| 5 | `export` | 从 guest 文件服务读取有限文件内容 |
| 6 | `shutdown` | 交还成功后停止接单并同步 Files，回执后由宿主停止 VM |
| 7 | `open_console` | 唤醒或刷新同一代 Xsh 的控制台 |
| 8 | `exec_stdin` | 传入有界标准输入，启动普通 XOS 程序并交付 wait 结果 |

agent 对每个 `request_id` 只发送一个最终结果。宿主断开或 guest agent 退出时，
所有未完成请求返回 `agent_closed`，迟到的消息不得匹配新实例。

## 8. 宿主错误域

宿主错误码独立于 XOS syscall 和 Files 错误值：

```text
ok
invalid_config
unsupported_profile
missing_image
image_not_regular
busy
invalid_state
host_resource
virtualization_error
guest_start_failed
console_closed
agent_unavailable
agent_closed
timeout
disk_io
unknown
```

错误记录至少包含 `profile`、`instance_id`、状态、操作名、单调时间和 Apple framework
原始错误的脱敏摘要。错误摘要不得成为新的稳定解析协议。

## 9. 磁盘与持久化

XEW 宿主拥有实例磁盘句柄。运行中的工作盘不能由宿主文件工具并发修改。文件导入导出
优先走 guest agent，agent 不可用时返回 `agent_unavailable`。

正常停止要求 guest 明确完成 `sync` 或关闭回执。强制停止只记录真实的 `forced_stop`
状态。重新启动同一实例必须复用同一 EFI variable store 和工作盘 generation。

### 首次创建工作盘

源码构建提供 512 MiB 的 `work_template.img`。本地独立包携带
`work_template.seed`，由原盘前 2 MiB 和这段数据的 32 字节 SHA-256 依序组成。
打包器逐块确认其余 510 MiB 都为零，并将全盘摘要与构建回执比对。
若有非零尾部则打包失败。包内 `profile.json` 记录 profile、build_id、盘长与原盘摘要。

受管启动先查找原始模板，仅在其缺失时读取种子。种子必须是长度精确的普通文件，
校验通过后才在私有暂存目录写入前缀、扩展到原盘长度并同步。
EFI 变量、机器标识与工作盘一同独占发布。已有实例直接沿用其工作盘。
这两种模板仅影响首次创建，交给 VZ 的工作盘格式相同。

## 10. 验收顺序

1. `validate_config` 拒绝缺失、重复、符号链接和错误 profile。
2. Apple Silicon 上通过 `VZEFIBootLoader` 启动 AArch64 XOS。
3. 通过 Virtio console 进入 `xsh>` 并完成双向输入输出。
4. 通过 Virtio block 创建文件、`sync`、停止、重启并读回。
5. guest agent 完成 `ping`、`query` 和 `exec`，验证真实退出码。
6. guest agent 完成受限 `import/export`。
7. 常驻实例接入 Xsh，断开重连，交还后执行命令，用同步停机和冷启动读回复核。
8. 标准输入与两路输出交替读写，跨管道容量、提前关闭、运行超时和旧客体兼容均有独立验证。

每一阶段绑定 XOS kernel、SDK、ESP、工作盘、macOS host binary 和 Apple 系统版本。
未运行的 Apple framework 行为不得借用 QEMU virt 证据。

## 11. 明确不属于 v1

- Intel Mac
- x86-64 macOS guest
- QEMU 作为 XEW 产品后端
- Hyper-V Gen2
- 透明宿主目录挂载
- 任意断电安全
- CPU 热插拔
- 图形桌面
- 宿主直接调用 XOS 内核对象

## 12. Apple 机器交接与授权分配

`apple_vz_aarch64_v1` 独立构建。EL1 入口物理地址为 `0x72000000`，前一页为交接页。
原有 boot_info v1 和 64 个 memory_region 槽之后，偏移 1600 处登记 Apple 专用
32 字节记录。字段依次为 u64 magic、u32 version=1、u32 size=32、u64 ESP PCI
instance（根总线 BDF + 1）、u64 UTC 秒数（全 1 表示不可用）。载入器检查
固件提供的 GICv3、CNTV 和 ECAM 布局，解析启动设备路径。内核只消费规范化结果。
偏移 1632 处跟随 136 字节私有拓扑，包含 u32 CPU 数量、u32 保留零和十六个 u64 MPIDR
亲和标识。EFI 检查 MADT 启用的 GICC 唯一且包含亲和标识 0，把它排在首位，
并核对 GICR 跨度每核 128 KiB。多核还要求 FADT 声明 PSCI HVC。EL1 以 64 位读取
GICR_TYPER，按亲和标识匹配各核，核验最后一帧及 SGI 目标范围。
该私有交接要求成套 EFI 和内核，原生 virt 仍用原交接页及入口。

次级 CPU 经 PSCI CPU_ON 启动，建立各自的 EL1 栈和向量入口，启用 SIMD、GICv3
接口和 CNTV。各核 PPI 27 触发抢占，只有 CPU 0 推进全局时钟。跨核唤醒使用 SGI 1。
所有核心就绪后启动核在持有内核锁时释放次级核心。空闲核可接管未执行的就绪线程。
同进程线程可同时执行 EL0 代码，内核入口串行。次级核空闲时将计时器间隔放宽至 100 ms。
每核在切换 TTBR0 时刷新本地 TLB，页表更新沿用内部共享域失效和完成屏障。
常驻 XEW1 保持单请求顺序，Xsh 的 `spawn-file` 支持并发提交。

sys112 v1 op12 沿用空输入和原 device_output。Apple profile 由构建时显式选择可信
DMA。初始 console 和 Files 按内核认证身份分别取得唯一 modern Virtio console
和排除 ESP 后的唯一工作块设备。权利限定为 QUERY、MMIO、DMA，不能指定实例或转授。
同类设备歧义拒绝。普通 grant 保持拒绝。允许 64 位 PCI MMIO，DMA 数据页仍限 DMA32。
首个 DMA 对象之前要求设备 reset 归零，撤权时沿用 BME 清除、状态观察和隔离页机制。
服务通过已有反向标准流搬运字节。驱动使用轮询，时钟和调度使用 GICv3 的 CNTV PPI 27。

## 13. 命令通道

命令模式可加一块现代 Virtio socket（1af4:1053）。用户态 XEW 服务通过独占 op12
领取该功能，向宿主 CID 2 的 4050 端口发起 STREAM 连接。每次启动只承载一个有序会话。
客体从配置空间读取 CID，源端口 4051。用户态服务持有 RX、TX、event 三条 split
queue，以 STREAM 确认、credit 计数、复位事件和长度检查维护同一条连接。
命令启动创建 Files、xew_agent、supervisor 和 console。supervisor 持有 Files 启动会话，
先等待控制台请求。agent 从单独的普通 Files 会话读取 ELF，一级创建额度只允许启动普通直接子进程。
缺少 socket 设备的独占交互启动直接运行 Xsh。

XEW1 帧沿用第 7 节，request_id 从 1 起逐次加一。响应的 message_type 为请求类型
与 0x80000000 按位或的结果。响应体前 32 字节为 i32 result、u32 outcome、i64 code、u64 pid、
u32 stdout_bytes、u32 stderr_bytes，随后顺序携带两个字节串。所有结构均小端，
payload 包括固定前缀在内最多 65536 字节。两种 exec 的成功结果来自 wait，outcome 沿用
process_outcome。其他响应的 outcome、code 和 pid 为零。请求方先等到当前响应才可发下一帧。
ping、query、shutdown、open_console 的请求体为空。请求 3 为 u32 argc 加 argc 个 NUL 结尾的 UTF-8
字符串。import 为单个文件名、NUL 和原始字节。export 为单个文件名和 NUL。
文件传输限 /xew 下的单个普通文件，工作盘由 Files 服务读写。

启动类型由宿主是否提供该设备选择。关闭应答表示受控会话已停止接单且 Files 同步成功，
宿主随后调用 VZ stop。没有应答时明确返回通道错误或超时。宿主强停与客体自行断电另计。

按次启动时先完成所需能力查询，再发送一个操作，收到完整响应后另发 shutdown。文件名、参数和文件上限
见[用户接口](../../tools/xew_macos/README.md#编译传入执行取回)。四字节 argc 与所有
NUL 计入 exec 的 15360 字节上限。回复 result 取值定义如下。

| result | 含义 | 宿主行为 |
|---:|---|---|
| 0 | 成功 | exec 按 wait 状态交付，其余返回 0 |
| 1 | invalid | 无效请求，125 |
| 2 | unavailable | 资源不可用，125 |
| 3 | io | Files、管道或 wait 失败，125 |
| 4 | launch | 程序装载或启动失败，127 |
| 5 | overflow | stdout 与 stderr 总量超过 65504 字节，排空后返回 125 |
| 6 | recovery | xypm 事务未能确认缺席，125 |
| 7 | timeout | 程序运行达到 30 秒，125 |
| 8 | busy | Xsh 未交还，保留会话。命令和正常停机均返回 1 |

错误响应只含 result，其余字段和输出长度清零。两种 exec 成功时的 outcome 为 exited、
faulted 或 killed。exited 返回 code 低 8 位，超范围另报完整有符号值，另两者返回 126。
请求 3 的 stdin 为 EOF，[请求 8](#16-命令标准输入)可传入字节。两个输出管道交替排空，
响应体不携带终端诊断。两种 exec 的 io 或 timeout
可能仍有活动子进程，立即关闭会话，宿主强停并记录同步未确认。
宿主连接、首个响应和关闭应答分别有 15、45 和 10 秒期限。

## 14. 常驻命令会话

`start` 启动后台命令实例，`serve` 提供前台入口。完成 XEW1 ping 后开放本机控制端点。
每次启动分配新的 generation。控制端点只接受本机相同 uid 的连接。每条连接发出一次
有界请求，可携带期望 generation，不匹配时拒绝；已经提交的请求不得自动重放。
宿主本地路径由 CLI 自行处理，实例只接收操作号和传输字节。实例持有机器锁到 VZ 停止。
无常驻服务时普通命令仍按次启动。

`status` 查询状态，`pause` 和 `resume` 串行调用 VZ，对正在执行的命令返回 busy。
`stop` 在暂停时先恢复，等待 Files 同步回执和 VZ 停止。显式 `stop --force` 中断
活动请求并记录未确认同步。任意时刻仅允许一个在途 XEW1 请求，连续请求共用一条
STREAM 并严格递增序号。空闲时可等待下一帧，已开始的帧和活动程序继续受期限约束。

本机控制连接使用 Unix stream socket，按已加锁的 machine.id 的设备号和 inode
命名。私有目录模式 0700，socket 模式 0600，连接两端均核对 peer uid。
客户端可通过 `XEW_GENERATION` 指定期待的代次。每条连接先传一个请求和一个响应，
4 字节小端长度后跟至多 128 KiB JSON，二进制字段使用 Base64。消息在 VZ 所在主队列
以非阻塞方式收发。连接数上限为 8，未完整提交请求的连接 5 秒超时。
命令执行中的客户端断开时，中止在途 VM 会话。成功接入的终端改用第 15 节的字节流。
实例持有者可在重新启动时清理同一身份遗留的 socket。此端点与 guest 侧 XEW1 帧分别校验。

受管启动在独占机器锁内原子发布 `last_exit.json`。启动前先写入新 generation 的
incomplete 状态，停止回调按相同 generation 写入最终记录。`last-exit` 在实例空闲时
按锁内身份读取，返回 mode、generation、单调 time_ns、reason、sync 和 vm_status。
只有 agent_stop 表示收到 Files 同步应答且 VZ stop 成功。宿主进程意外终止留下的
incomplete 记录报告未知退出码和未确认同步。交互终端的手动 sync 单独由 Xsh 报告。

## 15. 常驻控制台

`xew attach` 要求 stdin 是 TTY 和当前实例正在运行。TTY 下的裸 `xew` 优先接入
已有常驻实例，无服务时启动独占 Xsh。`xew run` 显式选择独占模式。常驻接入沿用
第 14 节的身份和 generation 检查。每一代首次使用可选操作前通过 query 查询能力，
接入终端要求 `capabilities` 中有 `console` 项。缺少此能力返回 `unsupported_profile`，旧客体仍可处理命令。

成功的 `open_console` 回复只有固定结果头。本机服务先回复 `console_attached`，
随后在同一连接上传送原始双向字节。客户端精确读到响应帧末尾，把紧随其后的字节交给终端。
同时只允许一个终端。接入期间 `status` 可查询，`stop --force` 可中断 VM，
其余操作返回 busy。终端接入、离开、宿主执行请求和交还完成分别显示
`activity=console`、`detached`、`busy` 和 `idle`。

常驻服务一直持有 VZ 串口。Ctrl-] 只断开本机终端，返回 0。终端收到 SIGTERM 返回
143，服务强停导致连接关闭时返回 125。客户端退出时恢复 termios。断开后保留最近
64 KiB 的串口输出，重连时先提示是否有省略，再发送保留字节。送往串口的待写队列
上限为 64 KiB，送往终端的待写队列上限为 128 KiB。超限断开该终端。
仍有待写输入时，服务仅接受重连、状态和强停。

启动时内核为 agent 和 supervisor 分配两条私有单向 sys81 v1 通道，控制者是 agent。
普通子进程不继承端点。请求为两个 u64 字段 `id, deadline_ns`，回复为
`id, parked`。Xsh 在接触 Files 或输出提示符前发出 `{0,1}` 并阻塞。
agent 在连接宿主前等待这条回复，期限为 3 秒。后续 id 沿用当前 XEW1 request_id。
零期限唤醒或刷新 Xsh，首次唤醒前检查 xypm 事务。重连时提示符和编辑器重绘当前已回显的输入。

终端离开后，ping 与 query 可直接执行。两种 exec、import、export 和 shutdown
先给 Xsh 一秒交还时间。仅在命令提示符且只剩四个常驻任务、没有待回收结果时交还。
编辑器拒绝交还，前台程序可能使等待到期。Xsh 丢弃过期请求，agent 忽略较早的回复。
未交还时返回 busy，宿主保持运行态，未取得同步回执。重新接入后可继续编辑、用 Escape
取消前台任务或用 wait 收集后台结果。Xsh 的命令历史和未提交行保留在客体内存中，
仅随当前 VM 存续。需独占维护时，先同步停止常驻实例，再用 `xew run`。

## 16. 命令标准输入

`xew exec [-i] [--] <name> [arg ...]` 默认按原请求 3 执行，子进程直接读到 EOF。
`-i` 选择请求 8。程序名为 `-i` 或 `--` 时在名称前使用 `--`。程序名之后的参数原样传入。
宿主在创建实例或提交请求之前读取标准输入，直到 EOF。读取失败返回 1，超过上限返回 2。
输入阶段不计入客体的 30 秒程序期限。实时键盘输入由第 15 节的终端提供。

请求 8 的 payload 由三段组成，长度单位为字节。

| 起始偏移 | 内容 |
|---:|---|
| 0 | 小端 u32 参数区长度 A |
| 4 | 完整的请求 3 参数区，含 argc、程序名、所有参数与每项的结尾 NUL |
| 4 + A | 剩余原始输入，可为空，可含任意字节 |

A 最大为 15360。输入上限为 `min(61440, 65536 - 4 - A)`。客体独立校验帧长、
参数区边界、argc、每项 UTF-8 与名称。格式错误返回 result 1。回复与请求 3 相同，
stdout 和 stderr 的总上限为 65504 字节。超限后仍排空管道并回收程序，再返回 result 5。

agent 用既有三条 4096 字节管道作为子进程的标准流。每轮向 stdin 尝试一次非阻塞写入，
再分别读取 stdout、stderr，检查非阻塞 wait 和单调期限。短写只推进成功的字节。
输入耗尽立即关闭写端。若子进程先关闭读端，丢弃尚未送入的字节，继续交付真实输出与退出码。
收到 wait 结果后仍读完两条输出管道。同步、恢复门禁、Xsh 交还和异常退出同请求 3。

query 在 `capabilities` 中追加 `stdin`，并报告 `max_stdin=61440`。
宿主按当前 VM 缓存一次可选能力查询。缺少能力时返回 `unsupported_profile`，
常驻实例继续接受已有操作，按次实例完成同步停机。旧宿主仍可使用请求 3。
新实例预装由独立 SDK 构建的 `/xew/cat`。旧工作盘可显式导入该 ELF。


## 17. 常驻空闲与唤醒

`XEW_IDLE_SECONDS` 以秒计，默认 5，允许 0 至 86400，0 禁用。
无活动请求、终端会话和待发送输入时，常驻实例由 running 经 sleeping 进入 asleep。
status 仅读取状态。下一条工作请求经 waking 恢复同一代次，stop 先恢复再同步停机。
转换中可暂存一条请求，其余返回 busy。手动 pause 保持 paused 直至 resume 或停机。
启动时确定 CPU 数与内存上限。手动暂停保留现有容量，自动暂停前可归还空闲页。

`XEW_IDLE_ACTION` 默认为 `pause`。显式选择 `stop` 时，达到相同空闲条件后
执行 XEW1 同步停机，释放这代实例的内存。若客体拒绝停机，重新计算空闲时间。
下一次无代次约束的命令沿用原工作盘冷启动。绑定旧代次的客户端收到代次失效。

## 18. Virtio balloon

常驻模式校验 ESP 同目录的 `balloon_v1`（32 字节原始 ESP SHA-256），匹配时添加
一个 VZVirtioTraditionalMemoryBalloonDeviceConfiguration。缺少或不匹配则沿用原拓扑。
Apple VZ 只接收唯一 1af4:1045。初始 EL0 agent 在连接前通过 sys112 op13 领取
QUERY、MMIO、DMA，完成 reset、VERSION_1、MUST_TELL_HOST、两条 split queue 和
DRIVER_OK。配置页允许写 actual 字段。队列内存仍受 DMA32 约束，队列中传输的是
4 KiB 物理页号，覆盖管理范围内的高地址 RAM。

`memory` 为本地控制动作，operation=0 仅读取最近回执，非零值指定 512 MiB 至启动
上限的工作容量。负载必须为空。宿主串行调整 VZ 目标，并发出 XEW1 私有 op9，
请求为小端 u32 目标借出页数。普通 perform 禁止转发 op9。agent 读取 num_pages
确认目标，按 256 个小端 u32 PFN 一批提交。inflate 前通过 op14 预留，deflate 的
used 项确认后通过 op15 归还。每批完成写回 actual。成功输出依次为借出页数、
调整前后空闲页数，均为小端 u32。缺少连续空闲区时允许部分收缩，VZ 目标回调到
实际容量，手动命令返回 1。设备或传输状态不确定时终止会话，保留未确认页。

`XEW_IDLE_MEMORY_MIB` 默认为 512，允许 0 或 512 至 49152。0 禁用自动借出。
进入 asleep 前缩至工作容量与空闲设置中的较小值，唤醒后先恢复工作容量再分派。
自动停机直接执行同步关机。命令进行中及 Xsh 会话尚未交还时不进行调节。

## 19. macOS 内存压力

宿主常驻控制器用主队列上的 DispatchSourceMemoryPressure 监听 normal、warning、
critical。`memory` 追加 pressure 字段，1、2、4 分别对应这三个级别，初值 1。
多标志合并时取严重者。事件只作用于本机控制器，复用 XEW1 op9 和已有同步停机。

* `XEW_MEMORY_PRESSURE=auto` 为默认值。warning 使空闲一秒的实例尝试缩到
  512 MiB 后暂停。已配置定时停机时沿用定时停机。critical 在空闲一秒后请求
  Files 同步和正常停机，释放该代 VZ 进程，后续无代次约束的命令可冷启动。
* `balloon` 将 critical 按 warning 处理，`off` 关闭监听。独立的空闲计时由
  XEW_IDLE_SECONDS 控制。手动暂停、活动请求、已接入或仍保留的 Xsh 和待交付
  输入阻止自动回收。恢复正常时撤销待执行的压力计时。已休眠的实例按需唤醒。
* 已休眠且需要进一步收缩或停机时先恢复 VZ 执行。恢复期间有排队请求就先恢复
  工作容量并处理请求。严重压力下客体若拒绝停机，保留该代实例。

物理分配器按 1 MiB 记录用户页最后一次释放的候选区域。借出时优先检查这些区域，
再次确认物理连续性和整段空闲，再从高地址补足。提示可过期，不参与分配授权。
`loan_pages` 仅计已确认借出量。宿主分别观察 VZ 客体映射的脏页、驻留页和
进程物理记账。脏页减少表示宿主可丢弃的页增加，驻留量由 macOS 调度。

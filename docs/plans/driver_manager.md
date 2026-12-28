<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XOS 用户态驱动管理器

**P 类设计与实施进度 · 2026-12-27**　首个目标为单核 PC QEMU 的 VirtIO 网络与 PCM。
依据[宪法](../xos_plan.md) C01、C20–C25、C28–C31。

本地实现已覆盖 [M0/M1 生命周期和控制](../work_log/249a3b3f_driver_manager_m1_xsh_pcm.md)
与 [M2 启动清单和匹配](../work_log/8b64dd81_driver_inventory_m2.md)。
实际命令和输出见[使用说明](../usage/supervisor/driver.md)。以下会话与判据保留设计意图。

把 `driver_manager` 做成 bootstrap supervisor 内的用户态模块。它回答三个问题：
这个配置能启动哪些驱动，谁正在使用指定设备，上次启动或停止卡在哪一步。
驱动仍在各自进程里操作队列和硬件。应用继续直接连接服务，管理器不转发帧或音频。

## 一次使用体验

以下是拟议的 supervisor 会话。例中镜像包含网络栈，运行配置显式允许相应 DMA，
网络和声音设备分别位于 PC 的 00:05.0 和 00:07.0。数字仅为示例。

```text
xsh> driver list
driver  mode   bus  instance  phase  last_check
net     stack  pci  41        idle   never
pcm     output pci  57        idle   never
xsh> driver start net 41
net 41 attempt=1 pid=23 phase=ready check=net2_resources
xsh> driver start pcm 57
pcm 57 attempt=2 pid=24 phase=ready check=pcm_status
xsh> driver stop pcm
pcm 57 attempt=2 phase=uncertain stage=stop_reply result=timeout
xsh> driver show pcm
pcm 57 attempt=2 pid=24 phase=uncertain child=running stop_effect=unknown
xsh> driver start pcm 57
pcm 57 blocked=previous_child_unresolved attempt=2
```

- `list` 读本次启动的配置与缓存，附最近观测的单调时间。`idle` 只表示本地无活动
  尝试。没有硬件证据时显示 `presence=unknown`，配置未指定实例时显示 `explicit`。
- `show <driver>` 刷新子进程状态，对正常运行者做一次有界只读探测，给出原始错误域、
  操作、结果、退出原因及最近成功时间。停止结果未知时只核对子进程，保留原始原因。
- `start net <instance> [raw]`、`start pcm <instance>` 和 `stop net|pcm` 为管理入口。
  旧 `net-start`、`pcm-start`、`net-stop`、`pcm-stop` 走同一记录，保留原输出标记和
  启动回执时点。新入口可等到有界探测完成。旧入口下次查询再确认就绪。
  `net-probe` 是会发包的短任务，单独登记其临时占用，退出即收集，不能拿来做健康检查。

## 为什么放在 supervisor

[设备授权 v1](../contracts/device_authorization_v1.md) 的 sys112 GRANT 要求真实
bootstrap supervisor 和它拥有的 building child。QUERY 也需要有效 grant。
独立守护进程既不能替 supervisor 授权，也不能靠 QUERY 枚举总线。当前
[supervisor 实现](../../src/user/programs/supervisor.cpp) 通过
[统一启动事务](../../src/user/programs/driver_manager.hpp) 为网络和 PCM 交付授权，
差异集中在镜像、权限、参数和协议。M2 复用 sys112 的编号，在 v1 追加只读 operation 16。

| 责任方 | 持有的事实与动作 |
|---|---|
| 构建配置 | 选择可信内嵌镜像、允许模式、固定实例或显式选择规则、DMA 策略 |
| 管理器 | 选择描述项、预留本地槽、创建子进程、交付授权、探测、停止、收集退出和显示原因 |
| 用户态驱动 | 用自己的 QUERY 核对设备类型与能力，检查通过再初始化、收发、清中断原因、复位 |
| 内核与平台 | 认证主体，校验实际设备、独占和权限，管理映射、IRQ、DMA、撤销及隔离 |
| 客户端 | 认证服务端点，处理断开与结果未知，显式连接新实例 |

## 配置与匹配

使用只读编译表，每项包含 `driver_id, mode, image_id, bus, instance_rule, rights,
probe_kind, stop_kind`。镜像标识由可信目录解析。调用者只选择驱动、模式和实例，
不能提交镜像路径、权限掩码或启动消息。一个常驻网络槽和一个 PCM 槽即可覆盖现状。

| 描述项 | 镜像与模式 | 显式权利 | 就绪证据 |
|---|---|---|---|
| net / stack | net_service · serve | QUERY、MMIO、DMA、IRQ | [net2](../contracts/net_service_v2.md) 的 query_resources 成功 |
| net / raw | net_service · serve_raw | 同上 | [raw v1](../contracts/net_user_driver.md) 的 information 返回 6 字节 MAC |
| pcm / output | pcm_service | QUERY、MMIO、DMA | [PCM v1](../contracts/pcm_service_v1.md) 的 controller status 成功 |

1. 先按平台、构建开关和模式过滤。缺 lwIP 时说明 stack 不可用，保留显式 raw。
   尊重 `XOS_NET_STATIC_INSTANCE` 对 serve 的限制，保留现有显式实例路径。
   PC 实例按 1 + BDF 编码，输入先检查完整十进制、溢出和 1–65536 范围。
2. 按配置精确选出一项。零项给出原因，多项报告冲突。按 `(platform, bus, instance)`
   互斥，同时限制同一服务的模式互斥。显式选择仅为候选，实际占用以 GRANT 为准。
   设备不匹配则结束本次尝试，禁止轮流给各个驱动授权来猜类型。
3. 沿用[DMA 策略](../contracts/dma_isolation.md)。默认拒绝 DMA 的配置不能通过
   管理命令切到受信模式。对已知策略冲突在创建前解释原因，对运行中拒绝保留原错误。
   `busy` 只说明申请被阻止，不能据此推断另一个 owner 的身份或 DMA 隔离原因。

**启动依赖。** 初始 Files 的封存块设备和 [virt 的 PL011](../contracts/aarch64_virt.md)
走 BOOTSTRAP_CLAIM。配置已知时可标为 `bootstrap`，仅列预期角色，拒绝普通启停。
Files 可能自身承载块驱动，管理表和驱动镜像必须能在工作盘不可用时取得。
PC ATA、PIO、显示输入另按原有接口接入。AArch64 virt 的 17 与 PL011 的 65536
均按各自资源域解释。其他平台需提供自己的设备来源和客体证据。

## M2 设备发现

PC 平台启动时已按 BDF 顺序冻结 PCI 资源表。内核保存每项的身份、类别和修订号，
通过[只读启动清单](../contracts/device_authorization_v1.md#12-pci-启动清单)向初始
supervisor 返回单条记录。引导至重启为一个清单生命周期。启动管理器无须先创建子进程
或向每个 BDF 试授。授权时仍由平台复核当前设备，驱动再校验实际的 VirtIO 能力。

[匹配器](../../src/user/programs/driver_inventory.hpp) 按序读取，限制最多 1024 项。
封存盘优先归为 `bootstrap`。其余按厂商、设备号和 class/subclass 识别网卡和 PCM。
只在全部条目有效的情况下交给启动逻辑。每类只有一个候选时可自动选取，多个候选时
由用户指定，安装配置预先固定的网卡必须出现在本次网络候选中。正在运行的服务
占用原槽，自动选择不能替换它。手动 `driver auto` 和构建时启用的开机匹配共用这条路径。
恢复门关闭常规命令时跳过开机匹配。当前范围为启动时发现，热插拔需另行定义代次和失效事件。

## 生命周期与失败语义

每槽保存当前尝试和上一条终态摘要。启动序号 `attempt_id` 在本次 supervisor 生命周期内
递增，耗尽时拒绝新建。它只用于关联回执。授权始终依赖受保护子对象与内核认证的端点。
临时授权 token、通道和待清理标志属于私有启动上下文，禁止进入输出和历史。

| 状态 | 进入条件 | 下一步 |
|---|---|---|
| idle | 无活动尝试 | 检查配置，预留槽，生成序号 |
| preparing | 本地槽已占用 | 创建子进程，在 prepare_child 中 GRANT 并创建私有通道 |
| starting | 已发出版本化 bootstrap | 用预期子进程身份验证端点及对应只读应答 |
| ready | 最近一次认证探测成功 | 记录时间，允许服务控制；新探测失败即撤掉就绪标记 |
| stopping | 已接受本地停止请求 | 发一次原生 stop，核对应答并等待退出 |
| uncertain | 启动、探测、停止或清理缺少结论 | 保留占用及失败阶段，按下述规则核对 |
| exited / failed | 已取得退出结果或确认无子进程，管理器清理完毕 | 归档结果，释放本地槽；下一次启动重新授权 |

**启动事务。** 预留 → spawn → prepare_child 内授权与开通道 → spawn 返回 → 发送
bootstrap → 按协议关闭临时端点 → 探测。创建前失败直接释放预留。prepare 或 spawn
失败先核对装载器对 building child 的回滚，再清理仍由本次持有的通道和 grant。
发送失败时请求终止已启动子进程，关闭通道、请求撤销并收集退出。逐项记录结果，
清理错误不能覆盖首个错误。已随退出失效的 token 按契约解释，不能用它操作替代实例。

**等待与故障。** 每次操作读取系统单调时间，检查加法溢出，连接、发送、应答及收集
共享一个绝对期限。初值建议网络 2 秒、PCM 3 秒。先核查 SDK 连接是否可有界返回，
超时约束须覆盖连接。仅对尚未发布端点等暂态做有界只读重查。无后台轮询线程，
在管理命令、现有等待返回和依赖方取用前核对。就绪只证明最近一次控制请求成功，
网络可达性、实际播放和设备回收各需独立证据。

**停止与恢复。** 子进程存活且只有就绪检查失败时，可再次检查或显式停止。
stop 已发而回执丢失时，冻结新启动和重复 stop，允许查询或使用现有监督终止路径。
停止应答成功后仍须取得退出结果。进程退出后记录 `stop_effect=unknown` 的历史事实，
不重放旧请求。只有管理器持有的清理义务已结清才释放本地槽。内核仍可因
[复位观察与 DMA 隔离](../contracts/pci_reset_observer_lifetime.md) 拒绝重新授权。
若无法确认清理，保留阻塞原因至本次系统运行结束。首版由操作者显式重新启动。

**收集只发生一次。** [wait](../usage/supervisor/wait.md) 会消费退出结果。
通用 `result_line`、显式 wait、服务 stop 和非阻塞检查必须共用结果分发函数。
在取消和终端恢复等提前返回前先记账。仅匹配当前子对象和尝试的结果能改变槽；
旧回执丢弃。查询遇到未知子对象不能推断干净退出。xypm 的网络下载、维护切换、
DNS 配置及 PCM 播放也从同一记录取状态。尤其是安装前检查须区分已停止与停止未决。

## 实施和验收

| 阶段 | 最小交付 | 判据 |
|---|---|---|
| M0 | 抽取现有两条启动路径和统一退出收集，增加 list/show | 宿主测试覆盖每个失败点、重复收集和过期回执；原命令的输出与退出行为回归 |
| M1 | 新增 start/stop、认证探测和超时诊断 | PC 客体逐项验证下表，保留镜像、配置、串口和资源差量 |
| M2 | 只读 PC 启动清单、自动匹配和按配置启动 | 普通进程拒绝、清单完整、无设备和多设备有明确结果、显式指定与重复启动行为可核对 |

| PC 客体场景 | 可核对结果 |
|---|---|
| 无网卡、错误实例、声音与网络实例互换、默认禁 DMA | 精确记录拒绝阶段，无错误 ready、越权或自动换驱动 |
| 旧命令启动，新命令查询和停止，反向再测 | 单一 owner，重复 start 不创建第二个子进程，原回执可解析 |
| stack、raw、PCM 分别启动，网络与 PCM 共存 | 各自探测成功，独立验证真实收发与播放，关闭一方另一方仍可用 |
| 发送失败、发布前崩溃、运行中退出、显式 wait 抢先收集 | 退出只记一次，旧 PID 和迟到应答不能污染新尝试 |
| 停止回执丢失、复位失败、再次授权被拒 | 保留未知结果，阻止重复控制，隔离页单列，拒绝原因可追溯 |
| 正常启停 20 轮与 xypm 下载后转维护 | 比较进程、通道、grant、映射和 DMA 页基线；未决停止阻止依赖操作 |

复用 `tests/virtio_net_guest.py`、`tests/net_service_guest.py`、`tests/pcm_service_guest.py`
的实际设备夹具。新故障注入和计数可见性需随实现补齐。首版为 supervisor 内建，
dash 无独立管理程序入口。未来若提供独立只读工具，再分别做 xsh 和 dash 客体验收。

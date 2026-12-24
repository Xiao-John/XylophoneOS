# N2 原生网络服务 v2

2026-11-25。登记基线 `08f3e13e`；实现分支先冻结本协议再实现。后续组合
`2baed87` 已完成[限定N2/N3客体验收](../work_log/ca46b580_network_multi_application_qualification.md)：
11项传输、13项生命周期和12轮撤销/槽复用。资格只适用于该记录的实际组合。
DNS/DHCP仍关闭；[N4提案](network_n4_v1_proposal.md)另列原生接口与启用门槛。

## 边界和兼容

用户态 `net_service` 独占原有 sys112 grant、VirtIO NIC 与 lwIP 2.2.1 NO_SYS 栈。
普通应用通过 `net2` 命名 IPC 服务操作连接，不接收帧、设备地址或 grant。使用现有
sys4/5、84–86，不新增 syscall，不依赖 bulk_grant_v1，不引入 libc 私有类型。
客户端须从可信启动者取得 service PID，并核验两个 IPC endpoint 的认证 peer PID。
同一服务进程发布的名称共享 accept 队列；按消息版本分派，名称不充当权限。

`net-start 41` 启动 v2 模式；`net` v1 名称仅保留 controller 的 stop 兼容路径。
受控 QEMU Virtio 网络镜像须在构建时显式选择 `--trusted-dma-without-remapping`；
默认镜像拒绝 PCI DMA，VT-d NVMe profile 不准入 Virtio。边界见
[DMA 隔离契约](dma_isolation.md)。
`net-start 41 raw` 是显式可信诊断 profile，沿用 v1 原始帧服务供旧 net_ping/TCP
探针复验；该模式全部运行进程须受信，不与普通应用隔离资格混用。独立
`net-probe 41` 保留 ARP/IRQ/reset 诊断。旧 v1 普通客户端在 v2 模式被拒绝。
移除构建中的 `XOS_LWIP_SOURCE_ARCHIVE` 后，v2 启动明确失败；raw/probe 仍可重放。
回退分支恢复 v1 模式，v2 客户端遇到缺失服务/版本错误退出，不隐式降级 raw。

## 固定线格式

`src/shared/include/xos/net_service_abi.hpp` 是布局来源；x86-64 little-endian，
64 字节报头后跟 0–1024 字节负载，线长度必须精确匹配。

| 字段 | 类型 | 语义 |
|---|---|---|
| version/action | u32/u32 | version=2；操作见下表 |
| sequence | u64 | 每会话从1严格递增，不回绕、不重放 |
| object | u64 | 连接 handle；revoke_peer 时为认证目标 PID |
| deadline | u64 | 绝对单调纳秒；请求必须在当前时间之后且最多30秒 |
| result | i64 | 请求=0；响应负数错误，send 成功为已接受字节数 |
| address/port/transport | u32/u16/u16 | IPv4 数值按网络阅读顺序，如10.0.2.2=0x0a000202；端口为整数 |
| length/flags | u32/u32 | payload长度；receive请求flags=容量(1–1024)，响应状态位 |
| reserved | u64 | 必须为0 |

| action | 值 | 行为 |
|---|---:|---|
| information | 1 | 服务额度与会话/连接数量；不暴露其它应用数据 |
| open | 2 | transport=1 TCP/2 UDP，address/port非零；返回新handle，TCP可能connecting |
| status | 3 | 返回connecting/connected/EOF/failed状态，失败返回终止错误 |
| send | 4 | TCP短写；UDP保留报文边界、允许空报文；成功只表示本地接受 |
| receive | 5 | TCP短读/EOF；UDP一条完整报文，容量不足保留报文并返回所需长度 |
| close | 6 | 有序TCP关闭；未读接收数据或关闭排队不足时返回would_block并保留连接；UDP释放 |
| cancel | 7 | 立即终止连接、释放用户态资源；已发送字节结果仍未知 |
| revoke_peer | 8 | 仅bootstrap controller；撤销该PID全部会话并拒绝其后续连接，直到服务重启 |
| stop | 9 | 仅bootstrap controller；停止接入、有限等待回复消费，然后关闭全部连接和NIC |

错误域为 -201 invalid、-202 denied、-203 resources、-204 would_block、-205 timeout、
-206 closed、-207 io、-208 unsupported、-209 buffer_too_small、-210 reset。
未知操作返回unsupported；版本、线长度、保留字段、重放等损坏关闭会话。
失败响应不携带有效负载；buffer_too_small的flags单独报告所需容量。
open/status的终止错误可带failed位。information成功负载固定32字节且flags=0；
open/status成功无负载，状态为connecting、connected或connected|EOF；send及控制
成功无负载且flags=0；receive成功仅允许EOF位。SDK逐操作核验这些形状，损坏时关闭会话。

## 权限、生命周期和预算

默认确定性 profile 为静态10.0.2.15/24、网关10.0.2.2，只允许向10.0.2.2非零端口
发起TCP/UDP；不允许应用绑定监听、广播、多播或修改配置。地址授权在分配PCB前执行。
十二个普通会话、另保留一个controller会话，每PID最多一个会话；每会话最多两个连接、
全局二十四个连接。handle在一次服务生命周期单调分配且不复用；服务重启使全部旧IPC失效。
会话不预留连接：12 个会话共同竞争 24 个连接，单会话仍最多 2 个。DNS 真实
未退休 ticket 总额为 4，包含已完成或超时但未消费的结果；满额拒绝新建，不截断
configuration 中的真实计数，保留旧 C++ 客户端的 `tickets <= 4` 校验。

每条会话使用两个现有内核 generic endpoint，最多 13 条会话会占用 26 个全局
endpoint；服务 accept 排队上限、客户端创建通道预算和其它服务继续共同竞争。
每个 readiness page 使用服务端一个 IPC-v1 handle 与一个全局 grant；服务显式
选择已有 16-handle profile，12 个页面需要 24 个 grant 映射（每端各一个），
仍受全局 16 grant、64 映射和物理页预算约束。旧内核或资源竞争导致提前耗尽时
按现有错误返回，不承诺所有页面总能同时建立。controller 不分配
应用 readiness page。v1 128 字节布局和每会话两个 record 保持不变。
最多16个撤销PID；表满返回resources且不部分撤销。

服务内部每次接纳分配不回绕的会话代际号，将IPC端点、待回复及其期限绑定到该次接纳。
撤销后同一轮复用槽位前关闭旧双端点并清空整份回复状态；代际不匹配时清理旧绑定。
代际号只在服务内部使用，线格式、连接handle和客户端sequence保持原协议。

每连接TCP接收环8KiB，读取前不扩大TCP接收窗口；UDP队列四条、每条1024字节，满时
丢新包并可查询计数。lwIP自身有界内存池，VirtIO队列满传递背压。每会话只保留一条
待回复，回复阻塞超过500ms、会话空闲60秒、对端关闭或格式错误均回收会话全部连接。
TCP连接建立受open请求原期限约束；没有自动重连/重发。服务轮转处理各会话，一轮
每会话至多一个请求、至多64个NIC帧，持续调用sys_check_timeouts并在统一单调域等待。
服务收到完整请求后重新采样单调时钟再授权，NIC轮询、其它会话或IPC接收期间跨过
deadline的请求返回timeout，尚未执行的open/send不进入网络后端。

TCP有序close在接收环或lwIP拒收缓冲仍有未读数据时返回would_block，保留handle、
原接收数据、已接受发送数据及回调。调用方继续receive，排空后用新sequence重试；
需要立即丢弃的调用方使用cancel。成功close表示lwIP已接管FIN和既有发送队列，
应用handle随即失效。锁定的lwIP 2.2.1在FIN段分配不足时通过TF_CLOSEPEND自行重试；
服务继续驱动计时器，并解除所有指向原应用槽位的回调，避免迟到FIN/RST影响复用槽位。
FIN成功接管后的远端确认和TCP状态回收继续遵循lwIP计时器；该返回值不保证远端收到。

客户端deadline超时关闭IPC会话；send可能已经交付，调用方不得自动重试副作用请求。
进程exit/exec/fault由现有IPC生命周期暴露断开，服务回收PCB；服务退出时reset/close
沿用设备契约。停止失败由内核quarantine处理，不冒称IOMMU隔离。

`sys_now` 是sys46纳秒向下取整到毫秒后取低32位，lwIP原生处理32位回绕；不校准新时基。
适配器随机源调用sys63，初始化熵失败则拒绝启动。lwIP当前TCP初始序列仍走上游
`tcp_next_iss`的计数默认实现；此前“TCP序列随机源调用sys63”的说明有误，ISN
加固须独立实现/验收。运行期熵错误锁存io后不再出帧；D1内部DNS准入使用可返回
错误的熵接口和有限抽取预算，见[N4提案](network_n4_v1_proposal.md#54-d1-当前实现边界)。
NO_SYS单线程服务不依赖pthread/TLS，DNS/DHCP/TLS与POSIX socket分别按N4/N5/N6推进。

## 验收与交接

宿主测试必须执行生产service_core和真实锁定lwIP后端：认证/地址拒绝、跨会话handle、
重放、配额、超时/关闭、TCP/UDP、短读写/EOF、背压和资源回收；host模拟不取得guest资格。
客体需重建镜像和匹配SDK，在xsh/dash运行多应用、取消/撤销/kill/restart、队列压力及
新鲜挑战HTTP，记录源码/SDK/ELF/镜像/夹具哈希、响应字节、资源基线及抓包。旧报告保持原样。

## N3 原生客户端与HTTP

`<xos/net_transport.hpp>`提供C++17便利API，继续使用上述v2线协议；没有新增字段、
操作号、syscall、POSIX errno或FD。单个client由调用方串行使用，每PID仍至多一个会话。

- `connect(expected_service_pid)`建立并认证会话；`close()`关闭会话和服务侧全部连接。
- `open(protocol, address, port, deadline, handle)`等待TCP建立或直接建立UDP关联，
  内部status轮询沿用原绝对期限；输出handle只在成功时可用。
- TCP的`write/read(handle, bytes, count, deadline)`可短写/短读；正容量read的0返回
  表示EOF。零容量调用立即返回0；发送空TCP内容不产生网络写入。
- UDP的`send_datagram`保留完整消息并允许0长度；`receive_datagram(..., required)`
  容量1–1024，返回0可为真实空报文。buffer_too_small给出required且保留队头供重试。
- `close_connection/cancel_connection(handle, deadline)`分别有序关闭/中止。收到有序
  关闭的 `would_block` 时直接返回，保留当前连接和同会话其他连接，调用方可先排空
  接收数据再关闭，或显式中止。调用方重试使用新 sequence。交付后结果未知时关闭
  会话，禁止自动重放。

每个请求发送前和收到回复后都采样同一单调时钟，调度停顿跨过deadline时返回timeout。
返回错误域保留本契约负数值；客户端因损坏响应返回io，不接受带多余数据的成功回复。

`browser_http::fetch`连接真实原生TCP，支持数字IPv4的HTTP GET，遵守同一个总期限、
部分写入、精确Content-Length和EOF；返回status、完整body范围及最终URL。最多5次
重定向且地址/端口保持同源；0次配置返回第一条完整响应。头部增量线性扫描后解析，
头上限16KiB、body上限1MiB；调用方可以进一步限制总缓冲区。DNS、TLS、压缩和chunked
等待后续阶段。浏览器在独立模块实施资源同源规则与导航总预算。

新增真实客体入口`tests/net_transport_guest.py`使用运行时生成的nonce与随机32字节
挑战，校验HTTP状态/字节、UDP字节、双向关闭、错误PID、关闭端口、服务重启和资源
回收。测试记录按实际执行分别标为passed/failed/not_run；固定工具链与QEMU缺失时
保留具体原因，不复用旧raw/纯parser报告取得N3资格。

## TCP readiness 和写半关闭扩展

可选操作 15–17 保持 v2 报头、操作 1–14 及既有错误码。先请求
`capabilities`（15，object、flags、length 均为零）；成功负载固定 16 字节：
`u32 revision=1, u32 flags, u64 reserved=0`。flags 的 bit0 表示 TCP readiness，
bit1 表示 TCP 写半关闭。旧服务返回 `unsupported`，应用可继续既有阻塞传输；
不得将旧 `status=connected` 当作可写证据。这些能力不增加目的地址权限。

`readiness`（16）请求携带当前会话的连接 handle，其余字段为空。成功负载固定
32 字节：`u64 generation; u32 events, readable_bytes, writable_bytes, reserved;
i64 error`。reserved=0，generation 非零；同一 handle 的可观察快照变化时递增且不回绕。
它是 level 快照版本，不是边沿计数，不建立订阅，也不预留后续读写容量。

| events 位 | 数值 | 含义 |
|---|---:|---|
| ready_read | 1 | 有已接收字节或可读取的有序 EOF |
| ready_write | 2 | TCP 已建立、发送方向开放，实际发送缓冲区和段队列仍可接纳字节 |
| ready_eof | 4 | 远端 FIN 已到达；接收环可能还有未读字节 |
| ready_error | 8 | error 携带既有 Net2 终止错误；之前收到的字节仍可读 |
| ready_write_closed | 16 | 本地写半关闭已接受 |
| ready_connecting | 32 | 连接正在建立，不能据此报告可写 |

`readable_bytes` 为接收环当前字节数，最大 8192。`writable_bytes` 为当下实际
发送缓冲容量；共享内存压力及另一操作仍可令后续 send 返回 would_block。
调用者必须检查实际读写结果并在等待后重查。F28 扩展到 UDP：readable_bytes 为
队头 datagram 长度，空报文也设置 ready_read；ready_write 是最多 1024 字节的
发送提示，实际共享池压力仍可令 send 返回 would_block。UDP shutdown_read 丢弃
已排队与后续输入，shutdown_write 拒绝后续发送，两方向独立且不产生 TCP FIN。
旧服务仍可明确返回 unsupported。
权限、代际、撤销、旧 handle、期限和资源上界均沿用原协议。

`shutdown_write`（17）请求只有 handle；成功无负载、无 flags，使用
`tcp_shutdown(pcb, 0, 1)`，将 FIN 排在已接受输出之后。保留 handle、接收环和
接收回调；重复请求成功且不重复 FIN。未建立连接返回 would_block，UDP 返回
unsupported；写半关闭后 send 返回 closed。其后仍需 close/cancel 释放应用 handle。
关闭排队内存不足时沿用锁定 lwIP 的 TF_CLOSEPEND 重试。LAST_ACK 的 ERR_CLSD
为正常结束；TIME_WAIT 进入后解除应用回调和指针，再由 lwIP 定时器释放 PCB，
不会把定时器持有的 PCB 地址保留给后续应用请求。

本扩展不提供事件订阅、阻塞 wait-set、POSIX 非阻塞 connect 或监听。等待者使用
同一个绝对单调截止时刻重查 level；实际 readiness 不等于消息已消费或副作用可重放。

## P1-F peer policy 认领（未实施资格）

为使 ClarkE 在既有 16 个撤销 PID 上限内反复创建和回收 renderer，P1-F 认领
可选 operation 21 `peer_policy`。本节只协调接口，尚不宣称实现或 guest 通过。
原操作 8 revoke 的拒绝策略保持；操作 19/20 及 capabilities revision 2 已由
P1-H 认领，本接口不占用其能力位，也不改变旧 revision 1 的响应。

operation 21 请求的 object 为目标 PID，16 字节 payload 为四个 u32：
revision=1、size=16、action、reserved=0。action 0 查询要求 object=0；
action 1 `release_retired` 要求 object 非零且不等于 bootstrap controller。
仅内核认证的 bootstrap controller 会话获准调用；普通 UI、renderer、broker
和任意自填 PID 均不能取得该权限。无关报头字段必须为零，deadline、sequence、
版本与会话身份检查沿用既有协议。

成功 payload 为四个 u32：revision=1、size=16、occupied、capacity=16，flags=0。
查询不修改状态。回收只移除该 PID 的撤销记录；重复明确的回收不影响其它 PID，
也不复活原会话/连接。invalid、denied、timeout、unsupported 等使用原错误域。
未知结果关闭本地会话并保留不确定状态，不把未知当成回收确认。

生命周期前提由可信 controller 保证：已运行的 renderer 必须成功 wait/reap；
从未运行的 child 必须由 loader 明确报告 never_started、abort_attempted 和
真实 kernel abort 返回零。启动/中止结果未知时保留撤销记录并终止本浏览会话。
UI 不提供可执行路径、PID 或回收命令，实际 PID 由 Xsh 自己创建并追踪。

旧服务可返回 unsupported；新 controller 在开始导航前调用只读 query 验明版本
和容量，无法确认时拒绝启动该可回收隔离模式。rollback 不隐式恢复 renderer
原始网络权限。实现验收须覆盖超过 16 次导航、普通客户端越权拒绝、实际 wait、
start 拒绝/abort 成功、abort 未确认、服务死亡和无关网络所有者继续可用。

## F20 资源观测

已认证会话通过既有 operation 1 取得一次服务端聚合样本。32 字节的 v2
`information` wire 格式不变。`sessions` 是全部已接纳会话，含占用的
controller 槽。`max_sessions` 是普通应用会话上限，另有一个专用
controller 槽。查询会话本身计入当时用量。现有配置满载时合法结果为
`sessions=13, max_sessions=12`。旧系统的历史资格是 9/8 和 5/4。连接计的是
仍公开有效的应用 handle。F28 使 lwIP 后续 FIN/TIME_WAIT PCB 在真实退休前
继续占原连接和进程树额度，因此实际分配仍可能因这些后台连接而失败。

`net2::session_client::query_resources` 和 `net2::client::query_resources`
使用已连接的会话，沿用认证 peer、绝对期限和请求序号，输出
`net2::resource_snapshot`。字段分列已用会话、会话总上限、普通会话上限、
已用连接、连接总上限、每会话连接上限、最大负载字节与累计接收丢弃量。
SDK 拒绝保留字非零、无效上限和超界用量。失败不写入调用方快照。
线字段 `udp_dropped` 保留原名与计数语义，含 UDP 队列满、超长 UDP
报文及协议分类前的接收缓冲分配失败，按该服务实例累积并饱和于 u32 上限。
该样本只含聚合数，不报告其他应用的 PID、句柄、地址、连接数据或配额归属。

Xsh `net-info` 沿用对所属服务的可信 PID 验证和原 `[net-info]` 行，
另以单次串口写输出 `[net-resources]` 记录。样本只在服务答复时有效，
没有预留后续容量。调用者不应据此推断 TCP PCB 池、DNS ticket、DMA、
排队字节或运行峰值；这些指标没有经本入口采集。

## F28 glibc connected UDP

`socket(AF_INET, SOCK_DGRAM, 0/IPPROTO_UDP)`、`connect`、`send/recv`、`read/write`、
`poll`、`shutdown` 和共享 FD 描述符接入同一认证 Net2 会话。每次发送是一条完整
报文（包括零长度）；超过 1024 字节在发送前返回 EMSGSIZE，不分片为多次 RPC。
接收先消费完整有界报文，再按调用者缓冲长度复制，短缓冲会丢弃同条报文的余部，
不会把其变成下一次接收。零长度 datagram 不是 EOF。O_NONBLOCK 无数据返回
EAGAIN；别名继续引用同一 socket 描述符。

本入口是既有 Net2 主动连接接口的 UDP 映射，不新增 bind/listen、广播或多播授权。
后续地址扩展保留该报文语义。[工作记录](../work_log/9bcb555c_f28_connected_udp_runtime.md)。

## F28 双栈 endpoint 扩展

`capabilities` 的显式 `flags=2` 返回 revision 3，bit4 表示 `open_endpoint`。
原 flags=0/1 继续返回 revision 1/2，旧客户端不接受未知能力的规则保持。
客户端只在成功协商后使用操作 21；旧服务对 flags=2 返回 invalid/unsupported 时，
新客户端明确报告 unsupported，IPv4 原操作 2 仍可使用。

操作 21 的报头 address/port/object/flags 必须为 0，transport 为 TCP/UDP；
负载恰好 24 字节：`u32 revision=1; u16 family, port; u8 address[16]`。
family=4/6；地址字节为网络顺序，port 为主机序非零整数；IPv4 后 12 字节必须为零。
成功和失败形状与 OPEN 相同；handle、deadline、额度、取消、代际与退出回收共用原路径。
`net2::client::open(protocol, endpoint, deadline, handle)` 与 glibc
`socket(AF_INET6, SOCK_STREAM/SOCK_DGRAM, ...)`/`connect(sockaddr_in6)` 接入此扩展。
不支持 scope_id/flowinfo，明确拒绝，不能静默忽略地址作用域。

确定性双栈 profile 同时使用 IPv4 10.0.2.15/24 与 IPv6 `fd00:2::15/64`，
默认目标为 `fd00:2::2`。IPv6 使用真实 lwIP ND、DAD、TCP/UDP 校验和与分片重组；
DAD 完成前 OPEN 返回 would_block。64 位目标显式启用 IPV6_FRAG_COPYHEADER，
避免上游 32 位 fragment helper 假设触发断言。原 raw 诊断构建仍是原 IPv4 profile。
可信安装 egress 条目可使用规范 IPv6 CIDR；目的授权仍在 PCB 分配前执行。
仅 global unicast/ULA 可授权，拒绝 mapped/scoped/loopback/multicast 与 DHCPv6 控制端口。
DNS 当前仍为 A 记录，SLAAC/DHCPv6 与通用路由配置不在此固定 profile 能力内。

定向真实栈覆盖 ND、DAD 后准入、IPv6 TCP 握手/回显、完整/空 UDP、IPv4 并行会话、
地址拒绝与关闭；glibc bridge 覆盖能力兼容、family 不匹配和 endpoint 线布局。
这些宿主结果不替代阶段后续匹配 SDK/镜像的真实客体组合记录。

## F28 认证进程树与真实传输额度

生产 service_loop 在接纳前对双向 endpoint 分别调用 sys84/query_peer_budget=4，
核对完整 PID、映像代次和祖先 domain 列表相等；任何失败关闭两个端点，不采用
客户端自报 PID/域。需要该认证查询的新内核，旧内核不静默变成按 PID 记账。
每个继承域共享 **4 会话、8 连接、2 DNS ticket**，嵌套新域同时计入所有祖先；
没有域的调用方共同使用一个保守组。可信 launcher 为普通应用根设置预算后，
fork/spawn/exec 自然继承；未安装该 launcher 策略的任意无域启动树不取得完整
树隔离资格，因为它仍可在 fork 后分别自建首个域。

DNS 已完成/超时但未消费的 ticket 继续占域和全局额度。成功 orderly close 立即
使公开 handle 失效，但真实 FIN/TIME_WAIT PCB 在退休前继续占原会话/树连接额度；
后续 OPEN 因此可能返回 resources。information 继续统计公开 handle，不伪装成
物理 PCB 计数。服务在 input/timer 后和新 PCB 分配前核对上游存活链表，不解引用
已释放的退休指针；exit/detach 同时中止尚未退休的 PCB，返还全部额度。

原生池扩为 TCP PCB 32（24 个公共连接外留 8）、UDP 24 + 最多 5 个 DNS/DHCP
私有 PCB、128 TCP segments、192 KiB heap 和 96 packet buffers；每会话接收环、
UDP 队列、128 字节 readiness page 与 VirtIO 64 descriptor 队列保持有界。
原生 profile 显式启用 ARP_QUEUEING；全局 24 项与每邻居最多 24 项共同限制
未解析报文，避免默认单包缓存使并发会话在同一邻居解析前互相替换已接纳 UDP。
真实栈验证 24 连接容量、同树耗尽时另一树继续收发/OPEN、FIN churn 拒绝和退出回收。

F28 的静态链路状态通过可选只读 operation 22 `link_status` 暴露。link down
立即退休应用代际；link up 经真实 IPv4 ACD 与 IPv6 DAD 后恢复新代际，客户端
显式重连与重开。旧 readonly readiness page 保留 owner 与所有原祖先额度，
直到真实外部 holder/mapping 消失并成功 local-release。普通树不能靠会话重连
或反复 link 切换耗尽全局 grant。布局、旧端 unsupported 与回收边界见
[链路恢复契约](network_link_recovery.md#static-ipv4ipv6-recovery-f28)。

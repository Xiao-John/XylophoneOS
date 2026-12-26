# sys84–86 IPC endpoint lifecycle

本契约明确既有 endpoint pair、readiness wait 和 service name 的进程映像
生命周期。文件回复的专用等待使用 sys85 的新增模式。

## 权属和替换边界

`sys_ipc_endpoint` (84) 创建的双向端点，以及 `sys_ipc_name` (86) 建立的同类
端点，绑定内核认证的两个进程身份。发布名称只用于发现；取得通信对象以后，
调用方仍须检查双方的认证 PID，服务须自行检查具体操作权限。

成功 `sys_process_exec_commit` 是旧映像的撤销边界。PID 可以保留，但旧映像
创建、持有或参与的 sys84–86 端点均失效；同一 pair 的两个方向一起撤销，清除
尚未消费的消息、尚未 accept 的连接和旧映像发布的所有名称。已阻塞的对端等待
被唤醒并收到 broken 错误；随后对旧句柄的调用按既有 invalid/denied 错误路径
失败。句柄使用单调 token，旧 token 不会指向后来建立的通信对象。

替换后的程序如需通信，显式重新发布名称或连接服务。服务观察到旧端点失效后
回收自己的会话/连接，再接受同 PID 的新请求；网络业务和恢复策略仍留用户态。

失败的 exec 保留原映像、名称、端点及未消费消息。撤销操作只在 entry、文件
会话、显式继承请求和 authority 的所有可失败检查通过以后执行。退出、kill 和
fault 的进程销毁使用同一个撤销实现，避免不同结束路径遗漏对象。

## 每主体资源额度

sys84 `create` 与 sys86 `connect` 按内核认证的 owner PID 共用最多 **4 个双向
pair**，每 pair 的两个端点只计一次。未 accept、已 accept、空/满队列、登记了
waiter 的 pair 同样计入；不能通过 drain accept、交给 peer 或换一个发现名称
重新取得额度。peer 接收已有 pair 不转移 owner，也不计为 peer 新建的 pair。
sys86 `publish` 每 PID 最多 **2 个名称**；重复发布自己的现有名称保持幂等成功。

限制在分配或写入输出之前检查，超额返回既有 `process_error_resources`；旧
pair、名称、消息及调用者输出保持原值。owner revoke 或任一参与者 close、
exit/fault/cancel、成功 exec 撤销 pair 后归还额度；失败 release、失败 exec
不归还。名称 unpublish/owner 终止后归还；失败 unpublish 不变。额度从现存
对象计算，避免独立计数与撤销路径不一致。名称上限与全局冲突分别判断：已有
他人名称仍返回 busy，不把命名冲突解释成授权。

共享头 `ipc_max_owned_channels` / `ipc_max_owned_names` 和 SDK manifest 的
`ipc_endpoint` 项公开限制。syscall 数字、请求布局、单调 token 和错误码保持；
旧二进制仍可使用原请求，超过新 profile 的额度收到原有资源失败。网络服务
可同时发布两个协议名，现有 Pumpkin/broker 流程保留其最多三个自建 pair。
全局池上限不扩大，仍可能因其他主体或系统资源压力提前失败。此机制保证单一
PID 不能占满 pair/name 池，不承诺整个进程树的预算、任意客户端数或防 DoS。

## 对端累计预算身份

sys84 action **4** `query_peer_budget` 新增只读认证查询：第二参数为调用者持有的
generic endpoint，第三参数指向 `ipc_peer_budget_snapshot`。它只接受 sys84–86
双向端点之一，调用者须为真实 sender/receiver；Files、sys81 和第三方泄露的
token 均不能用于此查询。内核记录创建端点时两侧的 image generation，查询要求
本方仍为该映像且对端存活、非 building/closing/replacement、代次与端点相同。

共享头 `xos/ipc_peer_budget_abi.hpp` version 1 的布局固定为 **288 字节**：
`u32 version,size; u64 peer_pid,image_generation; u32 domain_count,reserved;
u64 domain_ids[32]`。输入只有 version=1、size=288，其余字段必须为零；输出包含
对端的真实 PID、当前代次以及其继承的**全部**稳定预算域 ID，按升序排列。
未使用 ID 与 reserved 为零。没有显式预算域时 count=0，不虚构根域或按 PID
生成新额度。只有最近域会允许创建子域绕过祖先计费，服务须对全部返回域计费。

查询在既有非抢占 syscall gate 中完成；不改变任何预算、端点、进程或权限。
错误输入/地址返回 invalid，错误主体、失效 token、已结束对端或旧代次返回
denied；内核预算引用不一致返回 state。所有错误保留输出，SDK
`ipc_endpoint_peer_budget(endpoint, output)` 也只在成功时覆盖调用者变量。
预算 IDs 是一次原子快照，不是额度、授权或长期租约；服务为新会话认证并在实际
分配时重查。无域主体应使用服务的保守公共组，不能每个 PID 独立获得新根额度。

action 0–3、原 query_peer PID 查询和 syscall 号不变。旧内核对 action 4 返回
invalid；依赖树级计费的服务不能据此回退到 PID 或消息自报身份。回滚该机制时
同时撤下依赖它的服务版本。成功 exec、退出与 close 沿用既有整对撤销；新映像
重新连接获得新 token 与新代次。该查询不把网络策略、连接表或服务资源放入内核。

`tests/ipc_peer_budget_host.py --sanitize --output "$XOS_PEER_BUDGET_EVIDENCE"`
提取未改写的生产 sys84 分派、创建/撤销与认证代码，验证全部祖先、slot 重用排序、
32 域、两侧权限、旧代次、非法请求和输出保持。既有 native `ipc_endpoint_probe`
增加真实 query/拒绝/撤销检查；独立模块的 host 通过不替代阶段整合客体运行。

## 与其它 IPC 的关系

- sys81 通用 channel 的显式、静止继承沿用 [channel 契约](channel.md)；这里
  的 sys84–86 端点没有继承开关，不能借 sys81 的保留列表延长其生命周期。
- sys88 IPC v1 继续使用 [ipc_v1 契约](ipc_v1.md) 的 exec 撤销规则。
- 文件服务专用会话继续按现有 exec 规则重新生成不透明端点 token；已打开文件
  描述和 FD 继承由文件/装载契约定义。

## 通用端点绝对期限等待

sys85 扩展两个模式：`receive_until=5` 和 `send_until=6`，第三参数为绝对
`CLOCK_MONOTONIC` 纳秒期限。SDK `ipc_wait_until(endpoint, receive|send, deadline)`
选择这两个模式。只有既有 sys84–86 generic endpoint 可用，receive/send 分别
要求调用者为内核认证的 receiver/sender；不会授予新通信权利或开放 Files 端点。

| 条件 | 结果 |
|---|---|
| receive 已有消息，或 send 槽为空 | 0；就绪优先于已过期期限，但不消费/发送任何字节 |
| 未就绪，期限为 0 或已到期 | `thread_error_timeout` (-13)，立即返回，队列保持 |
| 未就绪，期限在未来 | 原子登记 blocked，ready/timeout/close 由同一内核等待生命周期裁决 |
| 等待中 peer close/revoke/退出 | `ipc_error_broken` (-7)；已经完成的 timeout 不被再次改写 |
| 已失效 token 或错误的主体/方向 | 既有 denied (-1)，不能据此回退到其他身份或权限 |
| 未知 mode 或旧 mode 携带不允许的第三参数 | 既有 invalid (-2) |

`UINT64_MAX` 表示无限等待；`UINT64_MAX-1` 仍是合法有限绝对期限，比较不通过
加法或有符号转换计算。调用方从相对时长构造期限时必须拒绝溢出或显式饱和，
不能把加法回绕当作较短等待。当前 tick 分辨率与 sys46 一致，不能提前超时，
不承诺抢占或外部服务响应的实时上界。

超时只结束等待，不撤回已发送的消息，也不能证明业务操作未发生。调用方必须
保存请求标识与待收回复，或按自身协议废弃会话；有副作用的 RPC 不得因等待超时
自动重放。返回 0 后仍应实际 send/recv 并重查状态，另一线程可能先消费就绪条件。

mode 0–3 的行为与参数保留；mode 4 继续仅用于 Files，并保留其原有先检查期限
的顺序。新 mode 在旧内核返回 invalid，调用方可以在明确能力协商后选择既有有界
兼容策略，但不能把 denied/broken/timeout 解释成旧内核缺少能力。新模式和两个
SDK manifest 同步，不新增 syscall 编号。

`--suite deadline` 客体用活而不答复的独立服务检查有界等待、消息保持、真实
阻塞就绪/关闭唤醒、过去/零期限与全宽期限；生产代码 host 提取在同一时间点
分别先 close 和先 timeout，证明两种顺序都只完成一次。

## 文件回复等待

sys85 的 `file_reply_until`（mode 4）接收端点 token 和非零绝对单调纳秒期限。
仅允许调用者经 sys22 取得且本进程持有的文件回复端点。源端必须为当前内核
认证的 Files 服务。其他端点和其他进程名下的 token 返回 denied。原模式
0–3 的 generic IPC 端点范围和参数保留。

队列检查和登记等待是一次内核操作。就绪返回 0，接收者另行读取队列。到期
返回 `thread_error_timeout`，Files 服务终止后尚阻塞的等待者收到
`pipe_error_broken`。内核使用既有等待队列及统一单调时钟，终止客户端时按
现有进程生命周期撤销等待。现行 Files 由引导绑定，退出时撤销会话 token。
glibc 经期限、请求序号、协议内容校验后才向应用交付响应。
[文件会话](glibc_files_v1.md)

旧实现只在进程销毁时清理 sys84–86，成功 exec 漏掉了这组对象。本次修复落实
新映像不能继承未声明通信权利和旧消息的边界，也使 N2 同 PID 重连及连接回收
成立。回退此修复会重新引入该生命周期缺陷；不建议以客户端重试代替内核撤销。

## 验收

`scripts/build_ipc_exec_probe.py` 用所选 SDK 构建独立 native fixture；
`tests/ipc_exec_guest.py` 将它装入同源系统，真实执行失败 commit、成功 exec、
新同 PID 认证连接、旧端点失效、旧名称移除、待 accept 消息丢弃以及精确资源回收。
fixture 只允许空 startup-v3 FD snapshot，并验证镜像、SDK、源码和程序哈希。

阻塞唤醒必须与调用前已失效分开验收。fixture 通过 native worker 发起等待，
同进程的主线程使用既有 sys50 观察真实 `waiting` 计数，确认只有目标 worker
已经阻塞后才触发撤销。结果严格要求 `ipc_error_broken`，不接受
`process_error_denied` 代替阻塞唤醒。线程机制单独编译，不启用 single-thread libc。

组合检查还包括 owner revoke、peer close、正常退出、fault 与 parent cancel。
每条路径同时登记满队列 send 和空队列 receive 两个等待，要求分别唤醒；再由
用户态显式启动同名服务，重新验证真实 PID、新端点、旧 token 不复活及业务往返。
创建权默认不继承、sys88 句柄按主体绑定、委派只能缩权、reply token 单次消费、
配额失败与回收通过同一客体探针交叉检查，不能将名称或消息中的数字视为授权。

2026-11-29 sys88 跨进程转交另需[接收方单次同意](ipc_delegation_consent.md)。
权限探针已加入双方许可握手，旧报告仍属于修改前的构建；action25/26 的新增
`ipc_exec_guest.py --suite delegation` 独立检查无同意注入、局部释放、丢失回复回执、
双向 exec、fork 不继承与 worker 退出恢复，未运行时不继承既有 lifecycle 的通过资格。

网络业务的恢复由 `tests/net_service_guest.py` 的专项验收覆盖；完整终端/显示/
Interactium 重跑、sys81 继承压力、SMP 与物理硬件资格单独记录。

# IPC v1 delegation 接收同意与本地引用释放

2026-11-29。sys88 version1 的安全扩展；不改变 legacy channel 协议和 grant
action24 的 pin/映射释放语义。实现和验收状态分别登记。

## 目的与授权边界

IPC v1 四类对象共用每进程八句柄预算。旧 delegate 仅验证来源权利和目标存活，
允许来源方未经接收者同意花费另一进程的预算。用户态无法单独阻止内核的收费，
且无 manage 的 endpoint/notification/wait-set holder 不能放弃自身引用。
因此内核必须在收费之前认证接收同意，并提供不依赖对象 manager 的局部释放。

跨进程 action2/9/13/20 要求接收者先执行 action25。许可绑定内核认证的 source
PID、source image generation、receiver image generation、对象类别、精确 rights
和 badge；`source_handle` 非零时还必须精确相等，零表示该来源下一件匹配对象。
PID、进程名、父子关系和可连接的服务名本身都不授予该许可。来源仍须持有 delegate
权，且转交不能增加来源权利。self delegation 只花费调用者自己的预算，保留旧行为。

## action25：单次许可与条件撤回

`ipc_v1_delegation_authorize` 为 88 bytes、8-byte 对齐：header@0、source_pid@16、
source_handle@24、badge@32、object_kind:u32@40、rights:u32@44、authorization_id@48、
mode:u32@56、reserved32@60、handle_out@64、reserved[2]@72。header version1/size88/reserved0。
kind endpoint=1、notification=2、wait_set=3、grant=4；grant badge 必须为零。

mode0 授权时 authorization_id、handle_out 必须为零，成功返回非零内核编号。每进程
最多一张未结束许可/回执；第二个线程得到 `busy`，既有记录不变，调用方必须显式串行化或重试。
许可不预扣句柄、不扩大八句柄上限、不创建 sender pending 队列。来源必须是存活、
非 building、非 closing 的其他进程。无效类型/rights/结构/标志不产生许可。

mode1 `finish` 时仅 authorization_id 非零，其余数据字段必须为零；只结束当前进程
仍匹配该编号的记录。尚未转交时撤回许可，handle_out 返回零；已转交时返回收到的
handle_out 并清理回执，供调用方核对回复，或在超时/取消/丢失回复后通过 action24/26
回收引用。成功转交后再 delegate 已拒绝，不必等待 finish。回执不会自动撤销已接受
引用。已结束、退出或 exec 后的旧编号返回 `stale_token`，不会误撤回另一线程的记录。
编号单调不复用，耗尽时返回 `resources`。

mode2 `query` 要求全部数据字段为零，仅观察调用进程自己的当前记录；成功返回
authorization_id、source_pid、source_handle、badge、kind、rights 和 handle_out。
没有记录时返回零字段。它不覆盖、不消费、不计费。许可是进程范围：发起线程退出或
取消后，其他线程可显式 query，再凭获得的编号 finish 并回收引用；普通并发请求
必须保留 busy，不能把 query 用作隐式抢占。copyout/COW 可写准备失败保留原记录，
finish 在完整输出成功后才清记录。原进程退出/exec 的内核清理不需要用户态回执。

四类 delegate 在完整参数/来源权限/目标生命期检查后、分配前验证许可。不匹配
返回 `denied`，目标配额和许可均不变；资源不足等失败不消费，调用者可以原样重试
或由接收者条件结束。成功只创建一个引用并消费一次，保留一个有界回执直到 finish。
query flag 不影响强制执行。

所有引用和许可编号在一次启动期间单调不复用。grant 的相同数值只标识同一存活
对象在不同 holder 中的记录，不能分配给后来新对象；已全局撤销的旧完成回执因此
只能得到 invalid_handle，不会解除新对象引用。

fork 不继承许可。任一端退出、故障、取消或成功 exec 时清理相关未消费许可；
已接受引用可以比 source 活得更久，因此 source 结束后仍保留 receiver 的完成回执，
receiver 结束时清理其全部记录与引用。失败 exec 不改变原地址空间的许可。
使用时再次比对 image generation，旧镜像授权不能转给
同 PID 的新镜像。精确 source_handle 已关闭时没有可转交的引用，接收者仍可通过
自己的编号结束许可；这不占句柄预算。对象 close/revoke 保留原失效规则，回执可能
返回已因全对象撤销而失效的数值；释放它的 invalid_handle 不代表仍占配额。

## action26：持有方局部释放

`ipc_v1_handle_release` 为 48 bytes：header@0、handle@16、object_kind:u32@24、
reserved32@28、reserved[2]@32。无 manage 要求；仅识别调用者持有的对应类型引用。
外来/过期句柄返回 `invalid_handle`，错误类型与非零 reserved 不改变状态。
grant 类型返回 `invalid_argument`，调用者必须使用 action24 `grant_release`。

成功删除一个引用、归还一个句柄 credit，使该值立即失效。其他持有者引用保留。
同一进程在该引用上阻塞的 receive/notification/wait-set wait 以 `closed` 唤醒，
不会借其他引用继续等待。已经受理的 call/reply token 保持原生命周期；局部放弃
call-only 引用不撤销其他 holder。最后引用销毁对象；最后 receive 权被放弃时，
沿用 endpoint 既有 last-receiver 关闭规则，pending call 得到原 `closed`/phase
结果，wait-set source 得到 closed 事件。manage close 仍是全对象撤销。

## 查询兼容与用户态迁移

新增 feature bit6（`0x40`），query-only flag bit2（`4`）。flags0/1 保持已发布
`0x1f`，flags2/3 保持 action24 扩展的 `0x3f`，flags4–7 返回 `0x7f`；所有未知位
及非 query action 的非零 arg3 被拒绝。SDK 第四参数 opt-in，原前三参数兼容。
旧二进制的无同意跨进程 delegate 会明确返回 denied；不得静默放行或增加配额。

调用双方通过现有已认证通道交换意图，由接收者授权，再通知来源方转交。所有
错误/超时/取消路径条件结束自己的编号并回收回执指出的引用。单许可
并发 busy 必须作为可恢复资源竞争处理，不能覆盖另一请求的许可。Net2 readiness
客户端在已认证服务会话的 bind 前授权一件只读 grant；WebKit shared-memory
通过既有 authenticated route 协商授权，不能只凭收到的 PID 自报身份。

`ipc_v1::grant_receive_state` 为串行调用方保留自己的授权输出缓冲和待回收 grant。
finish 的非 stale 错误保留该 id；成功或 stale 才结束本地许可状态。finish 成功后，
引用必须通过 `take_handle` 交给明确的持有者，或通过 `discard` 释放；释放暂时失败
保留引用，不允许新授权覆盖。该 helper 不使用 query，也不自动清理其他调用方的许可。

Net2 C++ 客户端和 glibc bridge 在 finish 失败后退役旧连接。后续 connect 先对自己
保留的 id 条件 finish，并回收该回执对应的引用，再创建新服务会话，避免服务端复用
已释放的 readiness binding。C++ 的 `recover_readiness` 可显式重试清理；glibc 由
既有锁保护的 reap/open 路径重试。若服务正常拒绝配额且 finish 成功、没有接收引用，
保留已认证连接，释放一个句柄额度后可在同一会话重试。WebKit 的一次交换持有独立 receive state；失败
关闭其专用 route，后续对同一 state 的调用只执行 abort/清理，不重新消费协议包。

调用方须让接收状态存活至清理成功。底层 `grant_receive_state` 析构不执行清理；
Net2 C++ 与 WebKit 接收封装的析构各作一次尽力清理，不保证在持续失败下完成。
若 finish 仍失败，内核许可/回执保留，可由应用明确协调后使用 process-level query
恢复；这不是封装可盲用的自动恢复。若 finish 已成功、只是 grant_release 持续失败，
内核回执已结束，query 不能重建该句柄；应保留接收状态重试，或由进程退出最终回收。

## 验收边界

需覆盖四类无同意注入后目标仍能自行用满八句柄；精确字段/身份/代际不匹配；
一次成功后重放拒绝；配额失败不消费；并发授权/条件撤回；局部释放及最后引用；
退出/成功和失败 exec/fork/revoke；旧查询 masks 和 action24。宿主提取生产函数
只能证明其覆盖范围，真实 guest 与 Net2/WebKit 组合分别验收，不能沿用旧资格。

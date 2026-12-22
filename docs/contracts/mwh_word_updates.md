# F13-C8 · 受控字更新与双队列唤醒

## 目标与调用方

MWH 需要先原子更新一个字，再按旧值选取至多两组等待者。独立的 op19 和
两次 op18 之间可能插入到期、异步捕获或映射失效，导致第二次失败时第一部分
已生效。新增通用比较交换与唤醒事务。内核只接受期望值、替换值和两个队列
上限。操作编码、表达式、条件、重试与错误翻译留在用户态。

## sys128

- op29 `query_updates`。request96 除公共头、操作号外全零。RSI 指向
  16 字节对齐可写的 information_updates。v7、176 字节、features=255，
  沿用 v6 的前 160 字节布局，追加 u32 update_seed_bytes=48、
  u32 queues_per_update=2、u64 reserved=0。旧查询长度、版本、功能位保持不变。
- op30 `word_update_wake`。request96 携带 binding、已交付 token、buffer
  和 length=48，RSI 和未用字段为零。buffer 为 broker 侧可读、8 字节对齐的
  update_seed，完整复制一次。v1 各成员按以下顺序排列。

| 偏移 | 字段 | 语义 |
| --- | --- | --- |
| 0、4、8 | u32 version、u32 size、u64 reserved | 1、48、0 |
| 16、24 | u64 first、u64 second | 目标内第一队列地址与更新地址 |
| 32、36 | u32 expected、u32 desired | second 的期望值与替换值 |
| 40、44 | u32 first_count、u32 second_count | 按顺序领取的两个队列上限，0 跳过该队列 |

## 权限与原子性

由已确认多上下文绑定的当前 broker 使用已交付给它的活跃 token。
继承现有绑定、镜像、角色和 token 校验。shape、address、denied、state、
stale 等失败沿用原错误。两个目标均要求 4 字节对齐的可读字，second
额外要求可写。即使队列上限为零也要完整预检。输入及权限校验失败无写入、
无唤醒。成功和失败均保留 token，不增加等待槽、长驻映射或异步请求。

在同一内核门下完成映射检查、对 second 的顺序一致比较交换、两次按
[字等待](mwh_context_waits.md)的 FIFO 领取。值不匹配返回 again 且不更改
任一队列，无条件更新也要提供匹配的期望值。成功后无需再做可失败的用户访问，
返回实际领取总数。两地址相同时第二次从剩余队列领取，单个等待至多计一次。
显式唤醒、超时、映射注销与捕获继续采用同一等待代次的一次性决议。
顺序约束适用于内核等待操作，用户态同伴仍可执行普通原子访问。

SDK 使用 available_updates 发现该能力。旧内核上依赖 op30 的调用返回
ENOSYS。回滚时停用依赖者，切回旧版内核与 SDK。验收覆盖两个真实等待、
失败后保持两队列、更新结果、旧接口发现、角色权限、陈旧 token 和资源回收。

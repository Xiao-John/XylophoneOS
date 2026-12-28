<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# Files v2 op46 read_pin_snapshot

普通文件、只读 open_pin、当前会话自有 handle。与 op30 一样使用绝对偏移，保持
打开描述的逻辑位置。请求 flags、reserved、name_length 为零。长度为零且偏移
为零时查询，成功 identifier 为 Files 自身 PID。其余请求 length 是要快照的字节数，
最多 256 KiB，整个范围必须在文件内。成功 identifier 为本次新建的只读 grant 句柄。
成功回复在 data 起始处有固定 16 字节控制记录（u32 版本 1、u32 本次快照字节数、
u64 identifier）。文件数据全部带外传递，内联文件长度 length、value、handle、
flags、reserved 和 name_length 均为零。错误回复无控制记录。沿用现有 4096 字节消息和错误码。

调用者按 [IPC 授权](ipc_delegation_consent.md) 单次同意来自 Files 的只读映射。
Files 在私有缓冲区完成全量读取，仅对有效字节建立不可写 grant，按内核认证
的会话 PID 委派，立即释放服务端引用。调用方在响应丢失时也需 finish 授权，
仅接受与内核回执一致的句柄和精确长度，复制后用 action24 释放本地映射及句柄。
旧服务不支持查询、配额不足或地址占用时可以继续在原 pin 使用 op30。
状态不明、校验或清理失败终止本次装载。回退先切回旧客户端，再切回旧服务。

服务每一轮都从内核重新核对每个已知会话。存在已知会话时，纯定位读取和无请求
轮次可连续跳过空槽至多七轮，第八轮重新探测全部槽位。会话断开、PID 改变、
非定位读请求或失败时立即恢复空槽检查。新会话最多等待七轮跳过，轮次不折算成时间。

# F28 connected UDP runtime

2026-12-06，基线为 F28 connect 修复 `59060f45`。本模块把已存在的 Net2 UDP
传输接入 glibc FD/运行库，不新增内核或线格式。每个模块按独立 PR 交付，后续
IPv6、进程树容量与整阶段组合继续推进。

## 生产行为

- SOCK_DGRAM/IPPROTO_UDP 分配独立类型的本地 route，正常 Files FD 描述符
  管理其别名、O_NONBLOCK 和最后引用回收。原 SOCK_STREAM 路径保持。
- connect 使用既有 Net2 UDP OPEN；send/write 保留整个 datagram，零长度也
  真正发送；超过 1024 字节在 IPC 前返回 EMSGSIZE。响应验证拒绝部分 UDP 发送。
- recv/read 一次消费一条完整 Net2 报文，只复制调用者容量并丢弃余部；空报文
  返回 0，之后无数据是 EAGAIN，不能伪造 TCP EOF 或将短缓冲尾部留给下次读取。
- 真实 lwIP 适配器提供 UDP readiness，空报文同样可读；读关闭清空队列并丢弃
  后续输入，写关闭拒绝发送，双向独立。共享页面继续绑定同一 handle/代际。

公开 Net2 操作、布局、额度和目的地址授权均保持。旧服务不支持新增 UDP
readiness/shutdown 时仍明确返回 unsupported。bind/listen、广播、多播未新增。
[接口说明](../contracts/net_service_v2.md#f28-glibc-connected-udp)。

## 针对性验证

`python3 tests/glibc_net2_socket_host.py` 通过。执行真实 glibc bridge，覆盖 UDP
类型路由、零字节发送、1024 字节上限、超限原子拒绝、短接收消费、空报文、非阻塞
无数据与最后描述符回收。

`python3 tests/net_service_host.py --archive "$XOS_LWIP_SOURCE_ARCHIVE" --output "$F28_UDP_OUTPUT"`
通过：**36 个真实 lwIP/service_core 场景 + 2 个生产 service_loop 场景**，包含
新增 UDP readiness、空报文和半关闭，以及现有 TCP/UDP 配额、背压和回收。
归档按 source_lock 核对 SHA-256：
`83729c274c499d3348e9fbbe043a3113f3fa8953e7efddc7c21c7fcbb1f2b7b1`。

`xos_file_runtime.c` 与公开 `socket.c` 的定向宿主编译通过
`-std=gnu11 -O1 -Wall -Wextra -Werror`。宿主 GCC 14.2.0。
公开 guest fixture 的旧“UDP 不支持”预期已更新。本次没有重新构建 glibc SDK
或客体，guest 资格留给同阶段匹配产物组合；旧报告不升级。

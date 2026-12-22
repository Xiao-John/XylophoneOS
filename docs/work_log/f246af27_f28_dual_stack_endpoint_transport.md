# F28 dual-stack endpoint transport

2026-12-06，基线为 connected UDP 模块 `2f80a0d0`，独立增量 PR。

## 实现与契约

Net2 增加操作 21 的 24 字节 endpoint 与显式 revision 3 能力协商，旧操作、
报头和 revision 1/2 响应保持。IPv4/IPv6 复用连接额度、代际、期限、授权、
取消和回收路径。原生 transport 增加 endpoint open 重载；glibc socket 描述符
保留 family/type，AF_INET6 connect 验证 scope/flowinfo，拒绝不支持的旧服务。

原生 lwIP 开启 IPv6 ND/DAD、TCP/UDP、分片重组，固定 profile 为
fd00:2::15/64 → fd00:2::2；DAD 完成前拒绝应用 OPEN。真实计时器回归初次发现
64 位 fragment helper 大于上游 8 字节预留而触发断言，显式使用
IPV6_FRAG_COPYHEADER=1 修正，重新执行后通过。可信 egress 配置可编译 IPv6
CIDR，授权仍不接受 DNS/DHCP 输入；应用不能使用 multicast/scoped/mapped 地址。

## 针对性验证

- `python3 tests/net_service_host.py --archive "$XOS_LWIP_SOURCE_ARCHIVE" --output "$F28_IPV6_OUTPUT"`：
  **37 个真实 lwIP/core 场景 + 2 个生产 service_loop 场景通过**。新增真实 ND、
  DAD gate、TCP 握手/回显、1024 字节和空 UDP、并行 IPv4、拒绝及回收。
- `python3 tests/glibc_net2_socket_host.py`：真实 bridge 的 IPv6 协商、family
  拒绝、操作 21 线格式与 connected UDP 收发通过。
- `python3 tests/net_egress_profile.py --output "$F28_IPV6_EGRESS_RECEIPT"`：
  **30 项解析与生成的 C++ 策略编译通过**，含规范 CIDR、host bits、scope 拒绝。
- 公共 socket/connect、FD runtime、C/C++ 线布局和原生 transport 的定向严格编译通过。

lwIP 使用 source_lock 对应的 2.2.1 归档，SHA-256
`83729c274c499d3348e9fbbe043a3113f3fa8953e7efddc7c21c7fcbb1f2b7b1`。
宿主 GCC 14.2.0。没有声称已完成真实客体资格；阶段组合待树预算与链路恢复模块
完成后执行。DNS AAAA、SLAAC/DHCPv6 和通用路由管理不在固定 profile 能力范围。

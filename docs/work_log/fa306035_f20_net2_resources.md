# fa306035 · F20 Net2 服务端资源观测

实现起点 `78c772ad`，目标验收已衔接主线 `ba13f9de`。Net2 服务从实际会话和连接表、lwIP 接收丢弃计数
生成已有 operation 1 的样本。SDK 在认证会话内验证并解码为 typed 快照，
Xsh `net-info` 在原行之后追加单次写出的资源记录。使用量含占用的
controller 槽，会话总容量因此为 5，普通应用仍为 4。无新 syscall、wire
字段、权限、配置或构建入口。详细口径见 [Net2 v2 F20 资源观测](../contracts/net_service_v2.md#f20-资源观测)。

## 实测

宿主 Apple Clang 21.0.0、Python 3.12.15、GNU patch 2.8.1。使用项目现有
lwIP 2.2.1 归档，SHA-256
`83729c274c499d3348e9fbbe043a3113f3fa8953e7efddc7c21c7fcbb1f2b7b1`。
宿主 runner 对归档和所有锁定补丁校验后构建真实后端。

```sh
scratch=$(mktemp -d)
c++ -std=c++20 -O2 -Wall -Wextra -Werror -I src/shared/include -I src/user/include \
  tests/fixtures/network/client_transport_host.cpp -o "$scratch/client"
"$scratch/client"
c++ -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
  -fno-sanitize-recover=all -I src/shared/include -I src/user/include \
  tests/fixtures/network/client_transport_host.cpp -o "$scratch/client_sanitized"
"$scratch/client_sanitized"
python3 tests/net_service_host.py --archive "$XOS_LWIP_SOURCE_ARCHIVE" --output "$scratch/lwip_ordinary"
python3 tests/net_service_host.py --archive "$XOS_LWIP_SOURCE_ARCHIVE" --output "$scratch/lwip_sanitized" --sanitize
```

- 原生 SDK transport 8 组普通与 ASan/UBSan 通过。完整 5 槽样本合法，
  10 种损坏用量/上限被拒绝，旧服务明确拒绝时保持原输出。
- 真实 lwIP 服务核心 35 个场景、生产循环 2 个场景，普通与 ASan/UBSan
  均通过。新增场景以 wire 样本检验空载、5 会话和 8 handle 满载、
  拒绝不增计数、撤销、复用、取消和服务退出归零。既有 UDP 压力场景
  验证同一字段的实际接收丢弃计数。
- 验收基准延续 4 vCPU、8 GiB RAM、40 GiB 磁盘的 ECS。此模块实现
  宿主定向检查未使用容器，稀疏源码树约 1.3 MiB，外置测试目录约 24 MiB。
  [客体生命周期 runner](../../tests/net_service_guest.py) 增加新旧输出核对。
  本阶段尚未在 QEMU 或 ECS 执行，待用匹配 SDK 和镜像跑同一 runner。
  Files、IPC、Mobius 和整机混跑的观察不由本模块外推。

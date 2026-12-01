# fa306035 · F20 Net2 服务端资源观测

实现起点 `78c772ad`，最终验收基于主线 `70890fc7`。Net2 服务从实际会话和
连接表、lwIP 接收丢弃计数生成已有 operation 1 的样本。SDK 验证认证会话的回复，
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
  `tests/fixtures/network/client_host.cpp` 的认证、限时和 readiness grant
  回归也分别通过普通与 ASan/UBSan 检查。
- 真实 lwIP 服务核心 35 个场景、生产循环 2 个场景，普通与 ASan/UBSan
  均通过。新增场景以 wire 样本检验空载、5 会话和 8 handle 满载、
  拒绝不增计数、撤销、复用、取消和服务退出归零。既有 UDP 压力场景
  验证同一字段的实际接收丢弃计数。
## QEMU 客体验收

交叉工具链为 GCC 16.2.0、Binutils 2.47.20260726、NASM 3.02。
本机使用 QEMU 11.1.2 TCG，较锁定的 11.1.3 低一个补丁版本。
客体配置为 1 vCPU、512 MiB RAM、稀疏 512 MiB 工作盘以及 QEMU 用户态网络，
使用真实 VirtIO NIC 和锁定的 lwIP 源。使用同一次构建的普通 SDK 编译探针。

```sh
XOS_LWIP_SOURCE_ARCHIVE="$XOS_LWIP_SOURCE_ARCHIVE" \
  python3 scripts/build.py --output-dir build/f20_net2_final
python3 scripts/build_net_lifecycle_probe.py --sdk build/f20_net2_final/sdk \
  --output build/f20_net2_final_probe
python3 tests/net_service_guest.py --system build/f20_net2_final \
  --fixtures build/f20_net2_final_probe --output build/f20_net2_final_result \
  --serial-only --revoke-rounds 2
```

| 绑定项 | 最终结果 |
|---|---|
| 运行源码 | `b09d4630` |
| 系统构建 ID | `9b2e9663c3cbcc85` |
| ISO SHA-256 | `006930b44c8144db209c95a505d6072f2ec7ef9f79ba137386705c6482424edf` |
| 系统清单 SHA-256 | `f1570732aff89dcd67ed561c2ce970588568b822c822636ffbefcf631c22a262` |
| SDK 树 SHA-256 | `0dc7c32e3aa742d2dbf1ed883bce182e2a73f1cd5ab2d36fa0096c704351f437` |
| 探针回执 SHA-256 | `6ac0e13dc7aef36d0002d997b68f615dcee5bc8d6cd9f50471395fd2d8823912` |
| 执行报告 SHA-256 | `ab2a33d5a6abe5895bcd81d70ef06a6ed279cf5264121cf159513b4907e80490` |
| 结果 | 13 项通过，含 2 轮撤销，执行报告所列日志和抓包摘要逐项复核匹配。 |

Xsh runner 从实际串口的两种记录逐次交叉核对。最终 15 条资源记录中有三类
用量：1 会话／0 handle、2 会话／2 handle、5 会话／8 handle。每次均显示
5 个总会话、4 个普通会话、8 个 handle 和每会话 2 个 handle 的上限。
达到普通会话上限后的接入被拒绝，计数保持，应用退出后恢复为 1 会话／0 handle。
Net2 运行时的内核对照（空闲页、任务、完成记录）恢复到 `(129360, 3, 1)`，
正常停服最终恢复为 `(129543, 2, 0)`。异常杀死服务时有 66 页 DMA 依设备
契约隔离，平台重启后恢复原对照。此前 `e2e0b4a6` 的较长串口字段版本也已
重建并通过 13 项、12 轮撤销，构建 ID `51934d54689be084`。最终将两处标签
缩短，最坏 253 字节，符合单次 console 写入的 256 字节硬上限，再独立复跑。

首档仍以 4 vCPU、8 GiB RAM、40 GiB 磁盘的 ECS 为准。真实 ECS 和整机混跑
未执行，当前客体也未验证 dash 的 operator 入口。此模块无容器，稀疏源码树
约 1.3 MiB，宿主定向测试外置目录约 24 MiB，两套客体验收外置目录峰值
189408 KiB。后续可从已有 Xsh 和 SDK 入口接入统一采样，进程树配额归因、
峰值和协议栈内存池等指标仍需独立证据。

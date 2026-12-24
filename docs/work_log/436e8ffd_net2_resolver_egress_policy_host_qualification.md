# 436e8ffd Net2 resolver egress policy host qualification

本记录认领 PR #641 的解析出站授权与宿主回归，基线
`7ac39e6627a2fbe4677c19404058192f764621c4`。跨线契约见
[网络出站授权](../contracts/network_egress_policy.md) 和
[已安装 DHCP/TLS 组合](../contracts/installed_dhcp_tls_composition.md)。

## 范围与选择

基线 `service_host.cpp` 在同一进程内同时构造三个 environment。真实 lwIP
只允许一个 active stack，故 `resolver_egress_policy` 在第 267 行初始化
第二个实例时以 SIGABRT 退出。按原有运行器把拒绝、备用缺权、双端点授权
拆为独立进程，另加服务专用授权用例。拒绝路径验证无 ticket、无查询和无出帧。

普通 UDP 53 规则也允许应用打开该 socket，这会扩张安装样本原有的应用权限。
`scripts/lwip_service_build.py` 和 `src/user/network/egress_policy.hpp`
支持显式的 `"scope": "resolver"`，仅限 IPv4 单播 /32 的 UDP 53。
既有无 scope 规则保留应用授权。三个 DHCP 样本和静态出站客体检查使用专用
规则。生成头验证真实安装样本保留应用 TCP 443，拒绝应用 UDP 53。
`dns_hardening_host.cpp` 的有效应答用例用服务专用规则接通真实 lwIP。
字段仅用于安装时生成的用户态常量，Net2 wire v2 和系统调用 ABI 沿用原版。

## 验证与复跑

macOS arm64，Python 3.12.15、Apple clang 21.0.0，使用临时源码子集。
`XOS_LWIP_SOURCE_ARCHIVE` 指向 lwIP 2.2.1，SHA-256
`83729c274c499d3348e9fbbe043a3113f3fa8953e7efddc7c21c7fcbb1f2b7b1`。
运行器按锁核验源码与补丁。安装 TLS 样本 SHA-256
`503cea9f02d8176ef2f5f2ca05670528193205ae5b12d97e466c540d9b4c9bdc`。

```sh
python3 tests/net_egress_profile.py --output build/egress.json
python3 tests/net_static_profile.py
python3 tests/net_dhcp_profile.py
python3 tests/net_service_host.py --output build/native
python3 tests/net_service_host.py --sanitize --output build/production
python3 tests/lwip_dns_hardening.py --archive "$XOS_LWIP_SOURCE_ARCHIVE" --sanitize --output build/dns
python3 tests/net_dhcp_stack_host.py --sanitize --output build/dhcp
```

以下均通过。运行结束后重新计算每份收据登记的输入摘要，均与测试时一致。
原始收据位于临时构建目录，清理构建时只保留本记录的摘要与复跑命令。

| 宿主检查 | 结果 | 本次收据 SHA-256 |
|---|---|---|
| 出站 profile 和生成头 | 42 | `d0d9d8c8a3bf80254115ad551ea4503e7b9baeb88823508e0330d502b092ddcc` |
| 静态 / DHCP profile | 静态 4 兼容、17 拒绝，DHCP 24 拒绝 | 标准输出 |
| 生产服务 / 循环 | 45 + 2 | `433295d84166bf0d296dd4dbf94a305b44c62845bbc6f4955a269e421e620cf2` |
| 生产服务 / 循环 ASan + UBSan | 45 + 2 | `4248ef7c3319741ec79e6480548ba44a96e75ed82b43223815c07e11de9af0df` |
| lwIP DNS D1 ASan + UBSan | 44 | `57e89d5476b13ff2e04cbdb8708884466588c7ee4ef20ed4e4c317d5b72c83e0` |
| DHCP ASan + UBSan | 21 | `6218e8b3109d0774baf499793ceafd4bc815a50699eee7c481e17e0621aca213` |

另用安装 TLS 样本生成 DHCP 和 egress 两份头，同时启用
`XOS_NET_DHCP_PROFILE` 与 `XOS_NET_EGRESS_PROFILE` 的生产
`service_loop.cpp` 通过 freestanding C++20 语法检查。
客体与 ISO 未运行。下一步按新样本重新构建和绑定安装凭据，复跑
`tests/net_egress_guest.py` 与 `tests/installed_dhcp_tls_guest.py`。

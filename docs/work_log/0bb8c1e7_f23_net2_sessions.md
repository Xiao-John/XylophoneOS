# 0bb8c1e7 · F23 Net2 普通会话容量（进行中）

## 认领

基于主线 `8fb1afc1`，本线单独处理用户态 Net2 普通认证会话由 4 扩至 8、
相应服务端容量和兼容及测试。认领范围为 `src/user/network/`、
`src/shared/include/xos/net_service_abi.hpp` 中会话容量声明、Net2 客户端
受影响的兼容逻辑与测试，以及 `docs/contracts/net_service_v2.md` 和本记录。
暂不修改 `docs/state.md`；多线共同状态由主协调者汇总。IPC handle profile 由
另一线负责；本线不改 kernel、IPC ABI、共享 IPC 头或该线的占用范围。

保留 Net2 v2 wire、旧 op19 readiness page 的 128 字节布局与每会话 2 连接。
旧 C++ 客户端把 configuration 中真实未退休 DNS tickets 超过 4 视为非法：
服务端必须实际限制同时未退休 ticket 到 4，不能截断返回值。先核服务双通道、
每进程 IPC handle、grant 和共享映射上限；只有具备明确资源闭环才能交付。
增加会话不会自动保证每个会话可同时持有连接或 readiness 页面，须证明实际边界
并如实记录限制。没有新增 syscall 或业务专用内核 ABI；若设计需要变更公共
wire/能力字段，先登记和协调再实现。

仅宿主定向检查与独立构建目录，源码树上限 128 MiB、无容器；系统构建或
客体验收前与主协调者协调。该记录是认领，不声明已实现或验收。

## 实现与宿主证据

Net2 普通会话 8、controller 保留 1；8 个全局连接和每会话 2 个连接保持。
`configuration.tickets` 统计全部实际未退休 ticket，`resolve_start` 在创建
resolver 订阅前检查全局 4 张额度。已完成或超时但未消费的 ticket 仍占额；
result、cancel、会话退出和配置换代才依已有生命周期退还。lwIP 订阅表也
保持 4 项，不因会话数增加而制造不可展示的 ticket。v2 wire 与 readiness
page 128 字节布局不变；本线不修改 kernel IPC 上限。

锁定的 lwIP 2.2.1 归档 SHA-256
`83729c274c499d3348e9fbbe043a3113f3fa8953e7efddc7c21c7fcbb1f2b7b1`。
生产服务核心加真实 lwIP 的 35 个场景、生产服务循环的 2 个场景分别以普通
及 ASan/UBSan 宿主构建通过。新增生产 service_core + 模拟 resolver 检查八个
会话、四张 ticket、完成/超时未取走仍计费、超额拒绝及回收；普通与 ASan/UBSan
通过。它不是与真实 DNS 对端通信的资格。基于主线 `8fb1afc1` 的历史 C++
client 和 wire 两份原始头、配合未变的支持头及模拟响应，验证旧客户端接受
9/8 会话信息与四张 ticket、拒绝五张；新客户端同样通过。初次真实 lwIP 宿主
构建因稀疏树缺少 VirtIO 头而中止，补入该源码目录后完整重跑；失败日志保留。

## 客体验收

包含已合并 #518 认领的候选 `d869c3233dd90d93acd192e79460115e5e7c9de9`
构建普通 native 镜像与匹配 SDK；2587 项构建源码逐项核对。执行入口：

```sh
XOS_LWIP_SOURCE_ARCHIVE="$XOS_LWIP_SOURCE_ARCHIVE" \
  python3 scripts/build.py --output-dir "$XOS_SYSTEM"
python3 scripts/build_net_lifecycle_probe.py --sdk "$XOS_SYSTEM/sdk" --output "$XOS_FIXTURES"
python3 tests/net_service_guest.py --system "$XOS_SYSTEM" --fixtures "$XOS_FIXTURES" \
  --output "$XOS_REPORT" --serial-only --revoke-rounds 2
```

QEMU 11.1.2 TCG、1 vCPU、512 MiB RAM 和 512 MiB 稀疏 FAT32 工作盘，完整
14 项生命周期检查和 2 轮撤销通过。八个普通进程与 controller 同时在线，
全局 8 连接满额及第九个普通会话拒绝可见。另以八个进程分别持有 readiness
页，IPC 样本从 0 grant/0 映射/0 backing pages/0 mapped pages 增至 8/16/8/16，
随后关闭进程后各项回零。服务存活时空闲页/任务/完成项回到 `(129350,3,1)`；
停服、异常隔离和重启依据报告分别记录，异常停止的 66 页 DMA 隔离不伪称
立即回收。报告、两次串口、宿主结果及哈希见
[证据清单](../reports/f23_net2_sessions_20261202/manifest.json)。

系统构建 ID `dd2e1a89e00e8a1a`；ISO SHA-256
`fcd89299d35c7c898ebf2ec999c992f59e7cf7e8e9ea3c32fbb5bf91ced31995`；
系统清单 SHA-256 `72ac8727333618688772cd3bf0e303368268b07e6d4676eaf893c87bb54d0191`；
SDK 树 SHA-256 `df12d29c2af01fcf15265f17463298d937bceb54879983891c5d2f10461392c9`。
首次客体在增加 IPC 直接采样前已通过，最终更换 runner 后重新构建并完整复跑。
真实 DNS 端到端四 ticket、旧二进制客体、DHCP/TLS 及 ECS 档混跑未运行；八会话
不预留全局 IPC、grant、映射、socket 或物理页。卷限制 512 MiB，峰值约 193 MiB；
317 项原始回执及 SDK 全量校验后回收卷，回执约 23 MiB，工作树约 20 MiB，零容器。

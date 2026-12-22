# F28 authenticated tree network quotas

2026-12-06。本模块基于 composition branch `codex/f28-network-base`：
已发布 #557/#566/#574 的网络提交 + #576 的 sys84 认证祖先域查询，底层保留
main `931a1d4` 的 MWH 更新。PR 只展示本网络模块，不重复 helper 内核改动。

## 生产变化

- 双端点认证的 PID、image generation、全部排序祖先 domain IDs 必须一致。
  每个域 4 sessions/8 connections/2 DNS tickets，无域共有保守组；嵌套域不能
  替换或绕过祖先。旧内核不支持身份查询时接纳失败，绝不信任自报域。
- 全局 12 普通 sessions + 1 controller、24 public connections；每 session 仍 2。
  真实 lwIP PCB/heap/segment/pbuf/ARP/ND 池同步扩容，VirtIO 队列保留 64 槽。
  服务用既有 16-handle profile 支持最多 12 optional readiness pages。
- FIN/TIME_WAIT 的真实退休 PCB 保留原 session/domain admission 计费；成功
  close 仍使旧 handle 立即失效。通过上游活动链表核对退休指针，在新分配前清理，
  不读已释放对象。exit/detach 终止活动及退休 PCB，避免反复 close/open 绕过额度。
- 已完成/超时但未消费的 DNS ticket 仍计费；全局真实上限保持 4，旧配置 ABI 不变。

## 必要验证

锁定 lwIP 2.2.1 真实 stack/core **38 个场景**与生产 loop **2 个场景**通过。
`tests/net_service_host.py --archive "$XOS_LWIP_SOURCE_ARCHIVE" --output "$F28_QUOTA_OUTPUT"`
完成编译；新树场景最初暴露 fixture 复用槽未重置客户端 sequence，修正后按同命令
编译选项重新链接 fixture，并执行 `--list` 全部场景及原 loop binary，全部通过。
新增覆盖 24 UDP PCB 准入、不同嵌套域共享根额度、无域共有桶、满树旁真实数据包
进展、FIN churn 及另一树新 TCP OPEN/收发、退出后的 PCB 归还。

`f23_net2_sessions_host.cpp` 与真实 service_core 的定向严格编译运行通过：
12 sessions、2-per-domain DNS、4 全局 retained tickets、完成结果未消费仍占额。
所有自研编译均 `-Wall -Wextra -Werror`，宿主 GCC 14.2.0；`git diff --check` 通过。

普通应用根默认预算由并行 launcher 模块补齐；本 PR 不独自宣称无域 fork 后自建
首域场景已隔离。静态链路恢复和最小多树/链路/退出 guest 组合继续推进；本记录
不把 host 验证升级成 guest 资格。

# F29 · Mobius drawable fairness

## 范围与行为

基线 `eadf9c501dea6b8e3dba43706019f90dad8b89e1`（共享上传模块 #570）。
G2 修复一个会话抢完全部 drawable 导致后来会话无法开首窗的问题。四个会话槽
各保留一个首窗额度，包含尚未连接的槽；余下四个槽可借用。因此孤立单会话
最多创建五个 drawable，其余三个会话仍各能创建首窗。释放的额外槽可再借用，
已接受窗口不会被驱逐。进程/会话退出沿用既有逐 owner 回收并返还借用槽。

全局仍是八个 drawable、每会话最多八个窗口记录、32,640,000 字节像素池。
不扩容数组、不新增 ABI；drawable admission 失败仍返回原 resources，并计入
原 surface_capacity_denials。ordinary/threading 共用 SDK manifest 明确保底和
借用规则，原 guest saturation fixture 与 runner 同步预期五窗、保留三槽。

服务已有的轮询每轮每会话至多一个请求、一个显示输入、一次损伤合成；G1
每次共享上传私有 snapshot 不超过 64 KiB，retiring grant 每槽每轮一次回收
尝试。这里明确该有界推进关系，没有添加忙等、重试风暴或额外调度器。

## 最小定向验证

`g++ (Debian 14.2.0-19) 14.2.0`，C++20、严格 warnings/Werror、ASan/UBSan，
直接链接实际 window_manager/service/dispatcher/service_loop 生产代码；control
fixture 另链接实际 launch_control.cpp。输出位于源码树外。

- `mobius_multiwindow_host`：261 checks PASS。第一个会话拿五窗并收到有界拒绝；
  其余三个真实 dispatcher 会话仍拿首窗，物理池恰好八槽；非法 owner 释放失败，
  正常释放后的槽可被另一个会话借用，焦点/输入仍工作，借用者断开释放两窗而
  保留其余会话。其余已有 frame/compose/resize/close 定向断言一并通过。
- `interactium_control_test`：18 groups PASS，包含认证 owner 的真实容量快照、
  五窗资源拒绝和退出回收，原授权/launcher/超期/身份代次路径保持。
- `git diff --check` 与公开路径检查通过。

没有运行全仓验收、长时压力、硬件 GPU 或 LeakSanitizer。以上为宿主模型结果，
不冒充客体资格。G1/G2 的实际共享映射、多应用合成输入和退出回收，将与并行
PCM 模块的同版源码/SDK/镜像统一进行最小真实 guest 闭环，另记证据。

## 交付

该完整容量模块独立提交 PR，随后继续实际客体阶段；不以此宿主结果宣称 F29
整阶段完成。ABI registry、专项契约和 SDK manifest 同步，不修改 docs/state.md。

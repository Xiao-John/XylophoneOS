# Daybreak 安全修复：实现与验收摘要

2026-11-29。本页归并四组 Daybreak 修复及后续 XYPm 发布交接的公开最小记录；
当前接口以所链接契约为准。
原始扫描报告与完整验证记录不包含在公开提交中，历史冻结资格保持原有范围。

<a id="sdk-inputs"></a>
## 宿主 SDK 输入与执行

[PR #471](https://github.com/Xiao-John/XylophoneOS/pull/471) 要求调用方独立提供可信的
SDK 归档摘要、源码归档摘要与源码提交；候选包内清单只证明一致性。通过认证的
私有快照进入解压，隔离边界由仓库构造，不直接执行候选外层 launcher；隔离建立
失败时拒绝执行。newlib 构建采用固定来源并拒绝未经认证的旧构建树。
GNU ar 的消费方统一使用有界索引、流式摘要及材料化预算。

定向宿主回归和 GitHub 上的严格实际隔离 CI 通过。变化检测同时覆盖长度变化、
相同元数据下的内容篡改及复制期间的变化；不以元数据代替可信摘要。
这些结果不构成新 SDK 发行资格。

[宿主输入准入](../contracts/host_sdk_source_admission.md) ·
[归档来源与预算](../contracts/archive_member_provenance.md)

<a id="release-handoff"></a>
## SDK 发布权限与产物交接

[PR #472](https://github.com/Xiao-John/XylophoneOS/pull/472) 固定外部 Action 的官方
提交，把构建与候选执行放在只读 job。独立发布 job 静态核对同一次运行的产物
身份、独立归档与清单摘要、成员集合及预算，随后才执行 GitHub 发布操作。
认证恢复保留原资产和来源身份。

定向拒绝边界及权限回归通过，实际跨 runner 上传与接收也通过。后者使用明确的
无执行占位资产，只验证交接机制；未运行正式发布工作流，没有新 Release。

[SDK 交接契约](../contracts/sdk_release_handoff.md)

<a id="xypm-release-handoff"></a>
## XYPm 发布交接与只读候选资格

[PR #475](https://github.com/Xiao-John/XylophoneOS/pull/475) 将四包发布分为
candidate、stage、qualify、promote、smoke 五个角色。写权限阶段只静态核验和
发布数据，构建及客体运行由只读阶段承担。交接认证独立 Artifact 身份、运行与
父阶段，核对源码、完整 SDK、installer 与四包回执、catalog 和系统产物；
客体运行前后复核相同输入。stable 系统在提升前构建，后续 smoke 恢复原产物。

`261051a9` 的 [GHCR 宿主交接与 guard](https://github.com/Xiao-John/XylophoneOS/actions/runs/46250310269)、
[严格实际隔离](https://github.com/Xiao-John/XylophoneOS/actions/runs/46250310204)、
[跨 runner 无执行占位资产](https://github.com/Xiao-John/XylophoneOS/actions/runs/46250310181)及
[公开路径](https://github.com/Xiao-John/XylophoneOS/actions/runs/46250310184) CI 通过。
[首轮只读候选 CI](https://github.com/Xiao-John/XylophoneOS/actions/runs/46250310268)
绑定测试合并提交 `d3d030e3`，完成真实候选构建、原 SDK 恢复校验和四包各自的
install、recover、removed 生命周期；运行前后 candidate、SDK、系统与源码身份一致。
结果限定为 `passed_offline_lifecycle_subset` / `offline_lifecycle_only`。
收尾修订的[最终只读复跑](https://github.com/Xiao-John/XylophoneOS/actions/runs/46251026755)
也已通过，绑定 `f5c5dfd7` 对应的测试合并提交 `7d4774f3`；四组最终宿主与路径
门禁也通过，见 [PR 检查](https://github.com/Xiao-John/XylophoneOS/pull/475/checks)。
两轮各完成 12 次真实启动，保持各自输入与产物身份；`recover` 为正常冷启动功能
检查后卸载，不含崩溃注入。首轮执行身份不改写。

宿主 synthetic 夹具不代替客体资格；只读离线子集也不包含 registry stage/promote、
在线 named 安装或五角色生产资格。作者既有 `r5` 发版和当前 IPC 主线上的独立
zstd 重放保留原记录，见[原验收入口](../reports/xypm_ghcr_ci_release_20261129/README.md)。
新流程公开发布与原 stable ISO 部署须由对应流程独立验收，不从旧记录转移。

[XYPm 交接契约](../contracts/xypm_ghcr_release_handoff.md)

<a id="desktop-admission"></a>
## 明确桌面准入与 hello 生命周期

[PR #473](https://github.com/Xiao-John/XylophoneOS/pull/473) 在现有用户态控制通道
上增加明确的桌面授权，绑定子进程 PID 与映像代际。普通 GUI 应用和会话 launcher
分别授权，GUI 权限不包含注册其他进程的管理权。未授权连接在占槽前被拒绝；
合法连接受单 PID 配额和 hello 期限约束，保留管理通道及桌面席位。
退出、映像替换与授权域结束清理关联状态。

`interactium-run` 启动获准 GUI；`interactium-session` 授予非 GUI launcher
明确的管理通道。Pumpkin、Aurora 和 SSG 入口已迁移。普通 exec 与 Dash 不自动
获得桌面权力，窗口归属和输入隔离继续生效。动态 launcher 的控制组合使用
既有扩展通道预算，不复用终端句柄字段。

生产准入、控制器、窗口与传输的定向宿主回归通过。真实 Interactium 客体覆盖
拒绝、未完成 hello 的回收、合法 GUI、输入和清理；Pumpkin 通过四次独立启动的
账户、桌面与注销流程；生产 Aurora 静态原生 launcher 的准入与回收检查通过。
Pumpkin 与 Aurora 使用原生 GUI 客户端，不代表 Qt/Mobius UI 或 PT_INTERP 验收。
宿主控制通道的 pipe 适配同时经过实际 FIFO 回归和对应客体流程。

[桌面准入](../contracts/desktop_admission.md) ·
[Interactium](../contracts/interactium.md) ·
[Pumpkin 登录](../contracts/pumpkin_user_login.md)

<a id="ipc-consent"></a>
## IPC 接收同意与本地引用释放

[PR #470](https://github.com/Xiao-John/XylophoneOS/pull/470) 的跨进程转交要求接收方
授予一次性精确许可，绑定来源身份与映像代际、对象类别、权限及可选源句柄。
父子关系、名称和已连接关系不产生豁免。失败不消费许可或接收方配额；未结束的
许可或完成回执不被并发请求覆盖。同进程转交保留既有权限检查。

完成回执支持丢失协议回复后的定位与恢复；完成输出成功后才清理回执。非 grant
引用增加持有者本地释放，grant 保留既有释放与映射检查。fork 不继承许可；
exec/exit 依据映像和引用生命周期清理。既有查询保持兼容，新能力显式查询。
Net2、glibc 与 WebKit 调用方迁移到接收授权和可重试清理；正常配额拒绝保留已
认证会话，允许释放额度后在同一会话重试。WebKit 新握手须同步重建两端。

生产函数及客户端的定向宿主回归、查询兼容和负控通过。匹配系统上的实际
delegation、lifecycle 与 holder-release 子集通过。匹配新静态 glibc SDK 的 Net2 客体子集也通过，覆盖接收许可、配额恢复、
真实 TCP、并发关闭、满 VMA 表下映射释放及受控窗口恢复。
容量夹具分别验证本地 socket 路由预算与共享 FD 预算，使用已实现的
`getdtablesize()`；通过 `dup` 共享路由填满 FD 表，检查耗尽、单槽复用及关闭。
资源查询能力边界见[资源容量](../contracts/resource_capacity.md)。

[接收同意契约](../contracts/ipc_delegation_consent.md) ·
[endpoint 生命周期](../contracts/ipc_endpoint_lifecycle.md)

## 验收范围与未验项

组合后核对各份回执的实际输入；受影响的宿主入口重新执行，未变输入保留原
执行身份。普通与 ASan/UBSan 结果只用于各自声明范围，未启用 LSan。
验收修订了退出确认、trace 断言、旧容量假设和旧 VMA 释放预期，旧失败记录保持原样。
TLS producer 同步绑定新增 IPC 头文件；此处只有构建回执输入核验，没有新 TLS 客体资格。
完整 WebKit 重建、Qt 桌面、动态 PT_INTERP 启动链、真实 copyout 内存不足、
线程取消、SMP 与物理硬件未获本轮资格；未覆盖完整 grant 矩阵或新发行资格。

## 公开工作记录的 Git 来源

下列原文均取自提交 `2fde6bf101bfe0113cda83003d8c9676113839e9`，保留当时的
阶段状态；本页上文记录后续实际验收。原路径改为本页入口。
既有 [source_index.json](source_index.json) 的冻结批次保持不变。

| 原文 | 字节数 | SHA256 |
| --- | ---: | --- |
| [da1f3089](https://github.com/Xiao-John/XylophoneOS/blob/2fde6bf101bfe0113cda83003d8c9676113839e9/docs/work_log/da1f3089_host_sdk_supply_chain.md) | 1504 | `335c92236922bc7c36b0aa3818f8a5154e0a1e9f3b099764b9511ec3e0459cce` |
| [9ad6f4b2](https://github.com/Xiao-John/XylophoneOS/blob/2fde6bf101bfe0113cda83003d8c9676113839e9/docs/work_log/9ad6f4b2_sdk_release_authority.md) | 1200 | `1834a99d3ab0371ce1b197828a56dd20bc767d7bd577902707e251b817766272` |
| [bb2ebc5f](https://github.com/Xiao-John/XylophoneOS/blob/2fde6bf101bfe0113cda83003d8c9676113839e9/docs/work_log/bb2ebc5f_explicit_desktop_admission_and_bounded_hello_lif.md) | 2799 | `4fabf01aa5e92248ebab5b961fc229a751218c42c8c69a0845ffcb20433b4925` |
| [166b29be](https://github.com/Xiao-John/XylophoneOS/blob/2fde6bf101bfe0113cda83003d8c9676113839e9/docs/work_log/166b29be_ipc_delegation_consent.md) | 2603 | `9934a562b41540a2a64e3ecb2594b55a77ffce13284bd40b520d535ceb16575e` |

后续 XYPm 交接原文取自提交 `f5c5dfd7c156f50e4d1deba8150b06de9e01d9e9`。
以下字节数和摘要对应该公开 Git 原文，原路径现保留为本页入口；不扩展冻结索引。

| 原文路径 | 字节数 | SHA256 |
| --- | ---: | --- |
| [docs/work_log/44489e9e_authenticated_xypm_ghcr_release_handoff.md](https://github.com/Xiao-John/XylophoneOS/blob/f5c5dfd7c156f50e4d1deba8150b06de9e01d9e9/docs/work_log/44489e9e_authenticated_xypm_ghcr_release_handoff.md) | 3578 | `b5b5189706315688e5b2642d61287f64a88b5890de021bc3554e46e56c353c74` |

<!-- SPDX-License-Identifier: Apache-2.0 -->
# XYPm 的 GHCR 发版流程

## 安装

在已部署 GHCR 目录的 Xsh 中运行 `xypm --install zstd`。目录为每个短名称
固定独立仓库与 profile 频道 `stable-glibc-four-ports-v1`。部署时配套提供
xypm、`/etc/xypm-ca.bin`、CA 摘要及 GHCR IPv4 出站配置。首次启用频道需要
部署支持发现的镜像，之后同一镜像每次安装都会重新查询频道。

客体使用匿名 HTTPS 读取频道，计算 OCI 清单摘要，再按该不可变摘要重新读取。
它校验 XPK 的 SHA-256、包 ID 与 profile，通过专用管道把已验摘要交给 Xsh。
Xsh 停止网络，单写者维护事务按同一摘要重新验包并提交。冷启动后用
`xypm info thirdparty.zstd` 回读。频道指针的发布者是所配置 GHCR 仓库的写入者，
通过 TLS 和预设 CA 认证。独立发布签名及防回滚未纳入这个频道。原有固定摘要入口
仍可用于不跟踪频道的部署。

## 首次登记

每个独立 GHCR 包首次设为 Public，并授予 XylophoneOS 仓库 Actions 写权限。
jq、Lua、lz4 和 zstd 使用各自的 `xypm-*` 包。日常发版沿用这些仓库。

## 发布新版本

在已审查的提交上创建新的 `xypm-release-r<N>` Git 标签并推送。每次发版增加
revision，同一 revision 不覆盖。GitHub Actions 自动执行以下步骤。

1. 验证锁定的上游输入与 Linux 构建工具链，构建同一 glibc SDK/profile 的四个
   XPK、xypm 和对应源码归档。此作业没有包写权限。
2. 发布作业核对候选清单，向各包推送候选 OCI 与对应源码，并匿名读回固定摘要。
3. 通过真实 QEMU 逐个执行 `xypm --install <包名>`，核对包摘要，断网冷启动后
   回读数据库并再次运行工具。
4. 确认目标版本标签不存在或已指向同一摘要后，发布正式版本标签及 profile 频道。
5. 用频道提升前构建的同一 ISO 执行 `xypm --install zstd`，核对发现的 OCI 摘要、
   XPK 摘要及冷启动记录。核对 ISO 的 SHA-256 未变。检查 Actions 附件中的
   `stable-evidence/report.json`、`deployed-iso.sha256` 和候选回执。

GHCR 标签按仓库更新。如果正式标签提升中途失败，使用同一候选输入恢复，先核对
已经写入的标签。部署环境中 GHCR/CDN 的 IPv4 地址变化时，需更新网络配置。

## 首次发版回执

`xypm-release-r5` 发布 jq `1.8.2-r5`、Lua `5.4.9-r5`、lz4 `1.10.0-r5` 和
zstd `1.5.7-r5`。已部署频道镜像通过 `xypm --install zstd` 安装新版本，断网冷启动
后回读 revision 和包摘要。[发版回执与串口摘录](../reports/xypm_ghcr_ci_release_20261129/README.md)

## Vim 候选接入

工作区候选用 `xypm-vim-release-r<N>` 标签复用相同构建和发布流程，XPK 为 `thirdparty.vim`，
包含 Vim ELF、完整 runtime、xterm terminfo、上游声明和本地修改材料。构建按
发布标签 revision 生成包；Vim、ncurses 和 terminfo 构建前清理继承的编译、
configure 缓存和宿主 terminfo 选择变量，候选构建阶段逐文件比较完整 runtime
与锁定的上游归档。Vim 编译时间固定为锁定源码归档的时间以支持重复构建，
它不是实际构建时刻；该新的构建路径仍需在实际发版环境完整复验。
候选源码归档取自当前 `HEAD`，准备阶段会检查归档范围内的已跟踪和未跟踪
改动；存在未提交输入时在下载或归档前拒绝，以免源码包和构建工作树不一致。
Vim 候选还收集同版本 GCC 的锁定源码、签名和 GNU keyring，检查编译器版本并
验证签名；这不单独证明工具链二进制与该上游源码逐字节对应。该新增流程尚未
在实际发版环境运行，最终工具链来源和成员义务仍需审查。
实际发布仍须先提供独立的 Public `xypm-vim` 仓库及 Actions 写权限，且必须通过
原来的候选验收和频道提升门。当前许可开放项未关闭，发布阶段会在任何远端写入前拒绝候选。许可审查闭合时，登记的
`qualified_xpk_sha256`、`qualified_sources_sha256` 和 `qualified_bundle_sha256`
必须分别与实际候选包、源码归档及 `SHA256SUMS` 一致，且清单中的所有文件
都须匹配；更换任一文件需重新审查。Vim 标签运行先保存候选构建产物；
审查闭合后可从包含该登记的 ref 手动运行同一工作流，指定原候选运行 ID，
复用原工件并重新检查摘要，再完成客体验收和提升。SDK 签名回执包含实际时间，
不能通过重新构建假定与已审查工件同摘要。此复用流程尚未在 Actions 实测。
带终端程序的版本还需
包含内置 terminal 映像与支持括号路径恢复的系统。此段描述候选实现，不代表
Vim 已发布或已在公开 GHCR 验收。

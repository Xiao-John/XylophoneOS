<!-- SPDX-License-Identifier: Apache-2.0 -->
# XYPm 的 GHCR 发版流程

## 安装

在已部署 GHCR 目录的 Xsh 中运行 `xypm --install zstd`。目录为每个短名称
固定独立仓库、OCI 清单摘要与 XPK 摘要。部署时配套提供 xypm、
`/etc/xypm-ca.bin`、CA 摘要及 GHCR IPv4 出站配置。更新软件需要部署含新摘要的
已审查目录镜像；设备不会用可变频道替换目录中的授权摘要。

客体使用匿名 HTTPS 按目录中的 OCI 摘要读取清单，并校验清单、OCI 层及独立 XPK
摘要。Xsh 停止网络后，把目录中的同一 XPK 摘要交给单写者维护事务重新验包并提交。
冷启动后用 `xypm info thirdparty.zstd` 回读。发布流程仍可维护
`stable-glibc-four-ports-v1` 标签供发布读回，但该标签不参与设备安装授权。

## 首次登记

每个独立 GHCR 包首次设为 Public，并授予 XylophoneOS 仓库 Actions 写权限。
jq、Lua、lz4 和 zstd 使用各自的 `xypm-*` 包。日常发版沿用这些仓库。

## 发布新版本

确认默认分支 HEAD 是已审查的发版提交，在该精确提交上创建新的
`xypm-release-r<N>` Git 标签并推送。每次发版增加 revision，同一 revision 不覆盖。
tag push 本身不取得包写权限；仓库 owner 核对 tag 后独立发送默认分支 dispatch：

```sh
gh api --method POST repos/Xiao-John/XylophoneOS/dispatches \
  -f event_type=xypm-ghcr-release \
  -f 'client_payload[tag]=xypm-release-r<N>'
```

workflow 先核 dispatch actor 和 rerun actor 都是仓库 owner，并核 tag 仍精确指向
承载本次可信 workflow 的默认分支 commit。普通 write collaborator 的 dispatch 或
rerun、已移动 tag、非当前默认分支 commit 都在任何包写 job 前失败。授权通过后 GitHub Actions 自动
执行以下步骤。

1. 验证锁定的上游输入与 Linux 构建工具链，构建同一 glibc SDK/profile 的四个
   XPK、xypm 和对应源码归档。此作业没有包写权限。
2. 发布作业核对候选清单，向各包推送候选 OCI 与对应源码，并匿名读回固定摘要。
3. 通过真实 QEMU 逐个执行 `xypm --install <包名>`，核对包摘要，断网冷启动后
   回读数据库并再次运行工具。
4. 确认目标版本标签不存在或已指向同一摘要后，发布正式版本标签及 profile 频道。
5. 用提升前构建的同一固定摘要 ISO 执行 `xypm --install zstd`，核对目录中的 OCI
   摘要、XPK 摘要及冷启动记录。核对 ISO 的 SHA-256 未变。检查 Actions 附件中的
   `stable-evidence/report.json`、`deployed-iso.sha256` 和候选回执。

GHCR 标签按仓库更新。如果正式标签提升中途失败，使用同一候选输入恢复，先核对
已经写入的标签。部署环境中 GHCR/CDN 的 IPv4 地址变化时，需更新网络配置。

## 首次发版回执

`xypm-release-r5` 发布 jq `1.8.2-r5`、Lua `5.4.9-r5`、lz4 `1.10.0-r5` 和
zstd `1.5.7-r5`。已部署频道镜像通过 `xypm --install zstd` 安装新版本，断网冷启动
后回读 revision 和包摘要。[发版回执与串口摘录](../reports/xypm_ghcr_ci_release_20261129/README.md)

## Vim 手工候选

使用 [Vim 候选工作流](../../.github/workflows/xypm_vim_ghcr_release.yml)的
workflow_dispatch 入口并显式给出 revision。权限限于读取仓库。
prepare、build 和离线核验使用同一提交，显式指定 `--port vim`。
默认四包的来源、SDK、目录和发布回执仍按上节核对。

`thirdparty.vim` 包含 Vim ELF、完整 runtime、xterm terminfo、上游声明和修改材料。
构建前清除宿主配置选择，按锁定归档核对 runtime，验证同版本 GCC 源码签名。
编译时间取自锁定上游输入。签名证明针对源码，工具链二进制来源另行核对。
安装候选需要带内置 terminal 映像和括号路径恢复能力的系统。
本地安装、交互和冷启动用 [Vim 客体探针](../../tests/vim_release_guest.py)复核。

该工作流仅构建并验证候选。runtime、ncurses 及工具链材料的发布审查见
[开放项](../../licenses/open_items.json)。发布前需重新核对 XPK、源码和完整
SHA256SUMS 三份摘要，接入受约束的正式交付流程。候选检查不授予写入凭据。

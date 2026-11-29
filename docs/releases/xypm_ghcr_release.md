<!-- SPDX-License-Identifier: Apache-2.0 -->
# XYPm 的 GHCR 发版流程

## 用户入口

已配置公开包目录的 Xsh 中，输入 `xypm --install zstd`。目录将短包名映射到独立
GHCR 仓库、不可变 OCI 摘要及 XPK 摘要。Xsh 先用同 profile 的 xypm 通过匿名 HTTPS
下载，再停止本次用到的网络服务并进入既有单写者维护事务。维护事务重新核对同一
XPK 摘要并安装；仅在事务提交、清尾且维护锁释放后报告成功。冷启动后用
`xypm info thirdparty.zstd` 可回读。管理员应从已验证配置配套部署目录、网络权限、
CA 快照和 xypm。

当前目录由部署方通过 `scripts/build.py --xypm-ghcr-catalog catalog.json` 封入
Xsh，需要配套的 `--net-static-profile`。CA 快照放在客体
`/etc/xypm-ca.bin`，其生成号和摘要来自同一目录。目录是软件来源的本地信任根，
版本标签用于发布和人类查看。更新目录需要重新部署镜像。该入口属于系统 Xsh；
dash 和其他进程启动的 xypm ELF 仍使用原有工具入口。

## 新包登记

为每个包创建独立仓库并在 GitHub Packages 设置中将其设为 Public 一次。把项目
仓库加入该包的 Actions 写入授权。四个现有端口使用
`xypm-jq`、`xypm-lua`、`xypm-lz4` 和 `xypm-zstd`。后续版本沿用这些包，
运行发版工作流时不需要逐包确认。

## 发布候选

构建端用同一个 glibc SDK 和 `xos-x86_64-glibc-four-ports-v1` profile
重新构建四个 XPK 与支持 GHCR 的客体 xypm。使用端口各自的源码锁，保存实际
对应源码、补丁、配方和许可材料。把产物作为同一仓库 Actions 运行的
`xypm-ghcr-candidate` artifact 上传，根目录提供：

- `jq.xpk`、`lua.xpk`、`lz4.xpk`、`zstd.xpk`
- `profile.json`、`xypm.elf`、`ca.bin`、`lwip.tar.xz`
- `sources.tar.gz` 及覆盖上述文件的 `SHA256SUMS`

构建完成后，受信任的主线发布任务可通过 `workflow_call` 调用
`.github/workflows/xypm_ghcr_release.yml`。首次接线或重跑时可使用
`workflow_dispatch`，传入候选运行 ID、`SHA256SUMS` 的 SHA-256 和 CA 生成号。
候选摘要必须来自可信构建流程。

工作流用 `GITHUB_TOKEN` 推送内容寻址的候选标签，并匿名回读四个独立仓库的
OCI 清单。对应源码以同仓库的内容寻址标签公开，XPK 的 OCI 清单记录该引用。随后用候选摘要构建客体，逐个输入 `xypm --install <名称>`，
比较实际 XPK SHA-256，冷启动回读包数据库并运行已安装程序。只有整套通过，
工作流才把候选摘要加上发布版本标签。同名版本若已指向其他摘要则停止。
目录、版本映射和 QEMU 验收记录作为 CI 产物保留，发布对应源码时保留同一套输入。
GHCR 只有逐仓库更新，若标签提升中途失败，可用同一候选重跑来收敛。

# XYPm GHCR 发布交接

本契约约束 `xypm_ghcr_release.yml`、`xypm_ghcr_handoff.py` 与候选和 named guest
身份回执。profile 固定为 `xos-x86_64-glibc-four-ports-v1`，包集合为 jq、lua、lz4、
zstd；发布保留 `stable-glibc-four-ports-v1` 标签，但客体目录只接受固定清单和 XPK
摘要；不新增 SDK 或客体 ABI。

## 权限与顺序

发版只接受默认分支上的 `repository_dispatch` 事件 `xypm-ghcr-release`。只读
authorize job 同时要求原事件 actor 与 rerun actor 都是仓库 owner、请求 tag 完整
合法、tag 当前指向本次默认分支 workflow 的精确 commit；任一条件失败时后继 job
全部跳过。tag push
本身不再触发任何带发布权限的 workflow。发布组串行，失败停止后继 job。各角色
使用新的受管 runner：

| Job | GitHub 权限 | 行为 |
|---|---|---|
| authorize | contents: read | 从可信默认分支核 owner 请求、tag 与 workflow commit，输出固定发版身份 |
| candidate | contents: read | 认证来源，构建 SDK、installer、四包，封存候选 |
| stage | contents: read、actions: read、packages: write | 认证候选数据，静态核验，只用 ORAS 暂存不可变摘要 |
| qualify | contents: read、actions: read | 验证原 SDK，先构建 catalog/stable 两系统，再运行四包完整资格 |
| promote | contents: read、actions: read、packages: write | 认证资格及所有父产物，只用 ORAS 提升已测试摘要 |
| smoke | contents: read、actions: read | 恢复原 stable 系统，按固定摘要安装 zstd，断网冷启动核对 |

写权限 job 只 checkout 可信默认分支，只含固定 Python、ORAS、仓库内静态接收/
发布入口及固定回执上传；不安装构建依赖，不执行收到的 launcher、SDK、ELF、
源码或 guest。candidate、qualify 与 smoke checkout authorize 已固定且与 workflow
commit 相同的源码 commit。
资格和 smoke 的 API token 只进入静态接收步骤。checkout 不保留凭据。
ORAS token 只经 stdin 登录，调用前从环境移除，私有临时 0600 配置正常/异常均
删除。匿名 readback 使用另一份空配置，不复用发布凭据或已有 Docker 登录。

外部 Actions 固定官方完整提交，升级时重新核官方来源，不退回可移动 tag：

- [checkout](https://github.com/actions/checkout/commit/11d5960a326750d5838078e36cf38b85af677262)
- [setup-python](https://github.com/actions/setup-python/commit/ece7cb06caefa5fff74198d8649806c4678c61a1)
- [upload-artifact](https://github.com/actions/upload-artifact/commit/ea165f8d65b6e75b540449e92b4886f43607fa02)
- [setup-oras](https://github.com/oras-project/setup-oras/commit/22ce207df3b08e061f537244349aac6ae1d214f6)，使用该版本固定 URL/checksum 的 ORAS 1.3.0。

## 可信输入与预算

Artifact ID/ZIP SHA256 来自 upload Action outputs；manifest SHA256 来自生产
该阶段的独立 step output。父 manifest 摘要也由前序 job outputs 独立传入。
收到的 `SHA256SUMS`、JSON 或归档不能提供自己的期望摘要。

schema 1 的 `handoff.json` 精确包含 schema、binding、phase、parents、files。
binding 核仓库名称/ID、run ID/attempt、source commit、workflow SHA/ref、
repository_dispatch event 和 owner 批准的 release tag；source commit 必须等于可信
workflow SHA。每个 file 只有 size/SHA256；阶段和父集合由代码固定。

| Phase | 固定数据成员 | 父阶段 |
|---|---|---|
| candidate | profile、四 XPK、xypm ELF、CA、lwIP、sources、SDK tar、source/installer/四包回执、SHA256SUMS，共 17 项 | 无 |
| staged | catalog.json、stable.json、versions.json、network.json、stage-receipt.json | candidate |
| qualified | 两 system tar、两 ISO、两 system manifest、qualify-report.json、qualification-receipt.json | candidate、staged |
| promoted | promotion-receipt.json | candidate、staged、qualified |

精确名称见 `phase_members`。SDK tar 上限 512 MiB，展开总量/成员数另由 capsule
解析器约束；sources 8 GiB、lwIP 128 MiB、ELF 64 MiB、单 ISO/system tar 2 GiB，
交接元数据 8 MiB；内部语义解析器可有更窄限额，XPK 保留自身格式上限。
ZIP 总预算按各阶段全部成员加有界压缩开销计算，不误用单文件预算。

接收先核 Artifact API 的 ID/阶段名称/未过期/长度/摘要及 run/repo/head，再核
当前 attempt/event/workflow path。有界下载并校验独立 ZIP 摘要后才解析；在
ZipFile 分配前限制 central directory 为 64 KiB 和精确成员数，支持单卷 ZIP64。
拒绝重复、额外、缺失、软链接、特殊文件、加密、越界尺寸和不支持的压缩。
manifest 独立摘要/binding 通过后逐项流式核长度/摘要；ZIP 哈希和解析使用同一
no-follow 描述符，结束再核文件状态。失败不放宽限制或退回整体读取。
另一 attempt 的旧文件不能改写身份后复用；须重跑匹配的新依赖链。

## 每个阶段证明什么

候选 profile、完整 SDK 库存/来源材料、installer 和四包内外回执必须一致。
SDK tar 保留原 manifest、完整 sysroot 和 source verification。写角色只静态
核全部文件；只读消费者解包原 SDK 后实际调用 `verify_profile`。原 `linked`、
`packed_guest_not_run` 状态保留，新的 guest 资格另记，不改写旧构建回执。

staged 证明 catalog.json 与 stable.json 均保留和 candidate 一致的公开不可变摘要，
不表示运行通过。revision 来自
触发 tag，目标限本仓库 owner 的四个 `xypm-*` repository。暂存和提升前另核
tag 仍指本次源码。网络配置只允许 catalog 地址的 HTTPS。

qualified 强制全四包功能生命周期、named 安装、断网冷读、完整且相同的
inputs_before/inputs_after；scope 为 `full_lifecycle_and_named_install`。
身份含当前源码、原 SDK/candidate、原 catalog、完整系统 artifacts/ISO，生成
catalog 头也须是实际 artifact。失败、缺项或漂移不能产生提升资格。

两套系统均在提升前构建，并嵌入相同固定摘要；qualified 携完整系统 capsule 和独立
ISO。promote 静态核 archive/manifest/report/ISO 一致，全部版本和通道 ORAS readback
成功后才产回执；可变标签不参与客体安装授权。GHCR 多标签无单一事务；失败可能已有部分合法标签更新，不能称
原子回滚；重试仍拒绝覆盖不同摘要的现存版本。

smoke 只恢复原 stable 系统，不重建；报告 scope 为 `named_install_and_cold_read`，
结束再次要求全部 artifact 和 ISO 身份未变化，按目录固定摘要精确验证 zstd。

## 回归与未完成门

`xypm_ghcr_security.yml` 只做宿主身份/权限/预算拒绝回归，不发布。独立
`xypm_ghcr_candidate_security.yml` 使用 synthetic revision 1，在只读 PR runner
构建真实候选、原生系统并运行四包离线生命周期；报告 scope 必须保留
`offline_lifecycle_only`，不能作为 GHCR 发布资格，生产 verifier 明确拒绝。

synthetic 库存、fake registry 和宿主测试均不是客体资格。旧固定 catalog 报告
保持原件，不能改绑 mutable channel、新源码或新 SDK。原两角色流程的
`xypm-release-r5` 已完成，来源为 `c9fd663d`，原始范围见
[首发回执](../reports/xypm_ghcr_ci_release_20261129/README.md)。作者另在
`3febc12f` 与当前 IPC 主线组合上完成已发布 zstd 的安装和冷启动重放；该记录
保留自身系统、SDK 与包身份，不作为新候选或五角色流程的资格。
后续使用新流程公开发布时，必须完成 authorize 与全部五个发版 job；
只读 PR gate 的离线子集不能替代对应的公开 named 安装与通道 smoke 资格。

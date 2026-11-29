# SDK 发布权限与任务间交接

本契约约束 `glibc_sdk_prerelease.yml`、`sdk_release_handoff.py` 与已有草稿恢复入口。
配套 [宿主输入准入](host_sdk_source_admission.md) 负责候选归档的认证与隔离执行；
交接本身认证本次任务来源和资产字节，不代替 SDK 运行资格。

## 权限与可信输入

- 工作流保持显式 `workflow_dispatch`。构建、安装构建依赖和资格验证位于
  `contents: read` 的 `qualify` job；认证下载的 token 仅进入下载及 preflight 步骤。
- 新 runner 上的 `publish` job 仅有 `contents: write`、`actions: read`，执行仓库
  中的静态接收/发布程序，不运行接收到的 launcher、源码、编译器或其他程序。
- 所有外部 Action 固定完整提交 SHA，checkout 不持久化凭据。更新 Action 需要
  核对官方来源及变更，不能退回可移动 tag。workflow guard 检查这些权限边界。
- ZIP 摘要来自固定 upload Action 的 job output；handoff 清单摘要来自已完成资格
  验证后的独立 pack step output。接收文件不能提供自己的期望摘要。

## 交接格式

`handoff.json` 的 schema 为 1，包含 `binding` 与 `files`。binding 精确匹配
repository 名称与 ID、head repository ID、run ID、run attempt、当前源码提交、
workflow SHA、head commit、tag 和 fresh/recover 模式。手动发行的 head/source
相同；只读 PR 测试将实际 merge commit 与 PR head 分别绑定，不混用两种身份。

files 中每个条目只有 `size` 和 `sha256`。fresh 只含五份规定资产及发行说明；
recover 只含五份原始资产、下载回执和新资格证明。没有收到的脚本或任意附件入口。
资产位于固定 `assets/` 子目录，SDK 和 source 归档的名称由合法 tag 推导。

接收顺序如下：

1. 核验 Artifact API 的 ID、名称、摘要、长度、过期状态与 workflow-run 身份。
2. 有界下载并校验独立 ZIP 摘要；此时尚未解析、解压或使用收到的 ZIP 内容。
3. 在 `ZipFile` 读取 central directory 前检查目录大小与成员数，支持单卷 ZIP64。
4. 核验唯一的精确成员集合、类型、大小和压缩方式；拒绝重复、缺失、额外成员、
   symlink、路径越界、加密和特殊文件。验证清单的独立摘要及全部 binding。
5. 仅按固定名称流式落地，并核对每个成员长度与摘要，再复核 package、资格证明
   和 checksum 集合的一致性。候选归档保持为不执行、不解压的发布资产。

单个归档预算为 8 GiB，元数据文件预算为 2 MiB；ZIP 总预算独立于单归档预算，
可容纳两个归档及有界元数据。central directory 上限 64 KiB，最多八个文件。
这些是宿主准入预算，不是目标 OS 的文件格式限制。失败不能静默放宽或退回整体
读取。更大的有效产物需要显式修改受信预算和相应测试。

重跑单个失败 job 不能冒用旧 attempt 的交接。需要新的运行或完整重跑来重新生成
和验证匹配 attempt 的产物；不能手工改写清单身份来适配旧文件。

## 发布与恢复

fresh 发布前确认 tag/release 未存在，以原子创建 ref 避免覆盖并发创建的标签。
先建立 draft，上传后核对精确资产集合、API 摘要、tag commit 和资格证明，再
发布并复核远端状态。已有 tag 或 release 不会被更新成另一套输入。

recover 保留原 release ID、原 source commit、原资产 ID/长度/摘要。认证下载
输出的 receipt digest 传入新的必填资格参数；跨 job 交接同时绑定原回执及新证明。
publish 沿用恢复入口的发布前后远端检查，validation commit 与原 source commit
可以不同。GitHub 跨 ref、资产和 release 没有单一事务；观察到变化时明确失败，
不能把失败的后置检查记作已验证的发布。

## 验证边界

宿主负例覆盖身份、摘要、成员集合、路径、类型、元数据预算和发布时序；大文件
用小于产物大小的进程内存预算检查流式处理。配置负例检查可移动 Action、带写
权限的资格步骤、环境 token 和发布 job 中额外的程序执行。

`sdk_release_security.yml` 使用明确标为 synthetic/inert 的占位资产，在两个只读
job 间执行真实 upload/receive。测试常量不是构建或客体运行结果；该工作流没有
发布权限，也不调用发布入口。完整 SDK 重建和正式发行须各自实际执行后认定。

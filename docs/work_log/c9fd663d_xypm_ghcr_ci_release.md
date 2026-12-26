<!-- SPDX-License-Identifier: Apache-2.0 -->
# CI 重建、GHCR 发布与客体频道发现

基线 `0d8e86bb`。候选 job 在隔离 SDK 内从锁定输入构建四个 XPK 和同 profile
的 xypm，发布 job 独立处理 GHCR 写入。候选镜像按固定摘要接受四包，频道镜像
使用 TLS 解析频道后按不可变摘要重读，使用专用管道向维护编排传回已验摘要。
工作流对现有标签冲突停止，SHA-256 绑定工具链和候选交接。

首轮发现构建隔离环境缺 CMake；第二轮匿名 ORAS 配置失败；第三轮 GHCR 对刚写入
的清单短暂报告不存在；第四轮验收镜像输出目录不合规。分别补入校验过的 CMake、
显式无凭据 JSON、有界重试，以及 `build/` 下的输出目录。四轮均未提升正式频道。
PR 后续把 Actions 固定到 CI 已解析的相同提交。

`xypm-release-r5` 的 [CI 运行](https://github.com/Xiao-John/XylophoneOS/actions/runs/46248026522)
成功。四个独立仓库的公开版本与频道均匿名复核。用提升前构建的频道 ISO 运行
`xypm --install zstd` 后，断网冷启动查到 `1.5.7-r5`，数据库摘要匹配。
[可复核回执](../reports/xypm_ghcr_ci_release_20261129/README.md)。

## 主线兼容性回放

主线 `f2e51629` 更新 IPC 授权与 Net2 客户端后，组合源码 `3febc12f` 重建系统
`be5dff80a08bf049`、glibc SDK 及同 profile xypm，再次安装 CI 发布的 zstd 并
断网冷启通过。macOS 构建改用 GNU patch 和 GNU Make。新增报告完整性检查通过，
全库的 19 项既有报告清单错误所指文件与主线一致。两项主线 IPC/Net2 宿主测试
在 macOS 受 Mach-O section 和 C 类型差异限制，本次未取得通过结果。

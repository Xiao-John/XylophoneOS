# Authenticated XYPm GHCR release handoff

## 范围与选择

为四包 GHCR 发布补齐独立 Artifact 身份和角色隔离，保留 tag 触发及提升前
构建的 stable ISO。写权限 runner 只静态验证数据并调用固定 ORAS；构建、
完整客体资格和最终 smoke 分属新的只读 runner。

新增交接模块、专项 workflow guard 与宿主负例，更新发布工作流，增加只读
安全 CI，为既有 ORAS helper 增显式临时 registry config。保留作者的重试、
匿名 readback 和系统输出位于 `build/` 的修复。共享 SDK handoff schema 不变。

候选/system provenance 由配套 builder 和 guest 身份改动提供，交接层独立认证，
不把自报校验和当可信根。格式与范围见[契约](../contracts/xypm_ghcr_release_handoff.md)。

## 验证与边界

宿主回归覆盖身份、父阶段、ZIP 成员/预算、凭据生命周期、发布时序和工作流
权限拒绝。可重复入口为 `tests/test_xypm_ghcr_handoff.py`、
`tests/test_xypm_ghcr_roles.py`、`tests/test_xypm_ghcr_workflow.py`，以及
`scripts/check_xypm_ghcr_workflow.py`；既有 `tests/xypm_ghcr_release.py` 与
`scripts/check_sdk_release_workflow.py` 一并核对。

本地专项宿主回归、既有交接回归、两套 workflow guard 和公开路径检查已通过。
新增只读 PR gate 尚未执行，其真实构建和离线客体结果须由 CI 独立记录。

fake registry、synthetic 包/库存夹具只验证宿主行为，不代表真实 SDK、客体或
公开仓库运行通过。完整运行材料私有保留，不把原始日志加入本记录。旧报告
未改写、未改绑。新增只读 PR gate 的离线子集与生产完整资格明确区分。

本地修复准备没有触发 tag、GHCR publication 或 QEMU。作者原两角色流程已完成
`xypm-release-r5`，来源为 `c9fd663d`；其回执和后续 Action 固定修正随作者历史
原样整合。作者另在 `3febc12f` 完成已发布 zstd 与当前 IPC 主线组合的安装和
冷启动重放，其原始记录也完整保留。#474 已合入主线，配套修复 #475 改为直接
面向包含该结果的主线。新流程的公开发布与原 stable 镜像部署资格仍需对应
工作流实际完成，不能从旧流程或独立重放转移。

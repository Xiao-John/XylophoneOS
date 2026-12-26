<!-- SPDX-License-Identifier: Apache-2.0 -->
# Xsh 按包名安装独立 GHCR XPK

在 `e0ef4a9e` 上实现由 Xsh 编排、xypm 执行的目录固定下载与维护事务。
未扩大普通进程的维护权限，也未放宽 TLS 关闭验证。低层独立拉取初试时，
lz4 的 TLS 连接提前结束；按名安装最终回放从四个独立 Public 仓库全部通过。

本地系统 `68b67ac39ff24810` 由 `scripts/build.py --quiet-demos-on-launch
--net-static-profile NET --xypm-ghcr-catalog CATALOG` 构建。用
`tests/xypm_ghcr_named_guest.py --image ISO --catalog CATALOG --profile PROFILE
--xypm XYPm --ca CA --output EVIDENCE` 运行实际 QEMU，并用同一份 FAT 盘断网冷启动。
安装前 OCI 摘要与 XPK 摘要由配置目录钉住。源码与产物摘要见
[验收回执](../reports/xypm_named_ghcr_20261129/qualification.json)。

新增 CI 采用先推送候选内容、后验收、再提升版本标签的顺序，并核验对应源码层与
最终标签。宿主回归覆盖布局稳定性、冷启动门与标签冲突保护。工作流未在 GitHub
运行，受信任的候选构建工作流仍需接入。目录更新需要重新部署镜像。
[固定发版方式](../releases/xypm_ghcr_release.md)。

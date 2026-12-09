<!-- SPDX-License-Identifier: Apache-2.0 -->
# c42e7d19 · Mobius MU1 runtime session-control contract

## 基线与范围

- 目标仓库：`Xiao-John/XylophoneOS`
- 开发基线：`main` at `6eb8e152aad08b5b981935651a51a4c7bb1bd1ea`
- SDK 预览：`xos-sdk-glibc-preview-4`，构建提交
  `6f5426d986aaa1f9f791dd9c1b254d85776872b6`。
- 本 PR 冻结 MU1 的桌面—会话控制协议边界；不实现运行时服务，不改变 syscall、
  Interactium ABI、xypm 包格式或现有准入协议。

## 变更

- 新增 `docs/contracts/mobius_session_control.md`：传输身份、帧版本、请求操作、
  状态机、幂等/结果未知、容量、隔离、回收及兼容要求。
- 在 `docs/plans/mobius_desktop_upgrade.md` 链接 MU1 专项契约，明确协议冻结
  不等于 MU1 实现完成。

## 重要限制

- 当前桌面会话仍使用退出码选择应用的顺序启动模型；常驻多应用尚未实现。
- 该契约是实现前冻结的设计，不是已运行代码的证明。
- Preview 4 release 和资产摘要已从 GitHub 发布元数据核实；本执行环境无法通过
  当前下载通道取得 373,776,790 字节二进制归档，因此本 PR 未声称已本地安装或
  用该 SDK 构建。后续 MU1 实现必须先下载并核验官方 `SHA256SUMS`。

## 验证

- 读取并核对当前 `session.cpp`、`main.cpp`、Interactium 控制 ABI/客户端、
  MU1–MU8 计划、开发纪律和 Mobius v2 历史记录。
- 未运行文档一致性脚本、编译、host 测试或 QEMU 客体：当前环境没有本地仓库
  checkout，Preview 4 归档也未能下载。不得将这些检查记为通过。
- 下一步：在 Preview 4 SDK 与当前 main checkout 上实现运行时双向请求/事件通道、
  控制器状态机和桌面集成，再分别执行 host 与真实 QEMU guest 验收。

## PR 范围

单独冻结 MU1 会话控制契约。实现、测试和组合资格留在后续独立 PR。

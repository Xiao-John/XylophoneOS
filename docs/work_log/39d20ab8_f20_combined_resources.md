# 39d20ab8 · F20 同客体资源观测

[联合验收入口](../../tests/f20_combined_resource_guest.py)在同一台 XOS 客体内
使用 Xsh 的 `files-resources`、`ipc-info`、`net-info` 和
`interactium-resources`。它复用各模块已绑定到普通 SDK 的本地探针，先确认
Net2 和 Mobius 的明确不可用状态，再启动服务确认连接数和 drawable 数真实为零。
随后保持活动网络连接和窗口，同时让另两个进程占满一个 Files 会话的句柄并
持有 IPC 通知、等待集、grant 和映射。逐项核对实际用量、首个拒绝的范围、
退出回收，最后关闭并回收服务。保留每次采样值及按样本计算的最大值。

## 重现入口

先合入四项 F20 生产模块，使用锁定的 lwIP 2.2.1 来源构建普通系统。
`XOS_LWIP_SOURCE_ARCHIVE` 指向已经校验的本地源码压缩包。

```sh
python3 scripts/build.py --output-dir build/f20_combined
python3 tests/f20_combined_resource_guest.py --system build/f20_combined --output build/f20_combined_guest
```

回执绑定系统、SDK、镜像、本地输入和各测试 ELF 摘要。采样顺序、真实
QEMU 内存/CPU/工作盘以及显式缺失的字段分别入报告。4 vCPU、8 GiB、
40 GiB 是 ECS 参考环境，仓库现行本机 QEMU 配置仅提供本地联合资格。
联合 guest 运行待模块合入后的验证档期。

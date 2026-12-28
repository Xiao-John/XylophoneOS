# `help`

- 控制台：原生Xsh（supervisor进程），先在 `xos64>` 输入 `run`，提示符 `xsh>`。
- 彩蛋依赖：无。
- 实现：`src/user/programs/supervisor.cpp`，装载机制见 `docs/e04_loader_sdk.md`。

显示实际的 ps、kill、images、[driver](driver.md)、exec、spawn、wait、stats、ipc-info、primtest、elftest、
ls、cat、stat、rm、edit、filetest、sync、exec-file、exec-driver/exd、spawn-file、mkdir、mv、type、trace 命令，按职责分组显示。
当前附加帮助参数会被忽略，不提供按命令检索。
1.0.0 的 AArch64 安装镜像从硬盘启动至串口 Xsh。x86-64 桌面安装镜像自动启动 Xsh 和桌面。注销后，可从串口 Xsh 输入
`desktop` 重新启动桌面会话。源码调试构建保留 `xos64>` 入口。

[返回索引](../index.md)


# `ps`

- 在用户态 `xsh>` 运行。PC 上先在 `xos64>` 输入 `run`，AArch64 virt 自动进入。
- 彩蛋依赖：无。
- 实现：`src/user/programs/supervisor.cpp`，装载机制见 `docs/e04_loader_sdk.md`。

列出存活/构造中的任务、PID、名字、状态和 tick。N=未首次运行，B=构造中，r=就绪，R=运行，W=等待。
已退出的任务会从列表消失。容量根据[系统构建策略](../../contracts/resource_capacity.md)确定。
ARM 工作槽在 `demo quiet` 后仍可看到 `supervisor`、`files` 和 `console`。

Apple Silicon 上用 `xew attach` 接入常驻 Xsh 时，还可看到受保护的 `xew_agent`。
后台程序退出后由 `wait <pid>` 收集结果，再交还常驻会话。

[返回索引](../index.md)


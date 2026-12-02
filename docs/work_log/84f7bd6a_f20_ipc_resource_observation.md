# 84f7bd6a · F20 IPC v1 操作员资源观测

依照 [F20 认领](../contracts/abi_registry.md#f20-服务端资源观测认领2026-12-01)
增加 sys88 action 27、SDK 包装、普通与线程 SDK 的共有能力记录和 Xsh
`ipc-info`。内核根据 bootstrap supervisor 身份允许聚合查询。整个读取在
已有 syscall 串行边界取样，无需推进其他调用或扫描其他进程地址。普通进程在
检查地址之前即收到拒绝。观测值和授权边界见 [IPC 契约](../contracts/ipc_v1.md#f20-资源观测)。

## 验证

```sh
python3 tests/ipc_v1_query_compat_test.py
python3 scripts/build.py --output-dir build/ipc_f20
python3 tests/f20_ipc_resource_guest.py --system build/ipc_f20 \\
    --output build/ipc_resource_guest
```

宿主使用三套 SDK 配置通过旧 feature query 兼容检查。本机以固定交叉工具链
新建 `ecae43ba604c95fc`，使用 QEMU 11.1.2 验收实际 SDK、输出和 IPC
对象生命周期。执行代码源为 `4f9b9744`，其后的工作记录不进入构建输入。
首个探针在单进程八个 endpoint 之后又尝试分配 grant，触及实际共享句柄额度，
以 3 退出。改用四个端点进程和一个混合对象进程后，真实端点池到达 32/32，
额外进程收到资源错误，四种混合对象与 backing/mapped pages 各观测为 1。
普通程序的查询及非法地址查询均拒绝。终止并收集进程后六个池全回到初始零
占用，空闲页／任务／完成记录恢复 `129479 / 3 / 1`。

| 产物 | SHA-256 |
|---|---|
| 系统清单 | `567d9903e19972c47ed7e80cf4ad8b123b743d758ebe195517b11091057181dc` |
| 普通 SDK 清单 | `380bd16e38363124cb68307b4395d99b48f90140bf494000ba61fb5a6fedea49` |
| ISO | `b60434d0dde0a81dd64c03795c5577aac5bfd594412988915e7a70ca6ee81938` |
| 探针 | `393fced0223fb359a239a228e25735b9d6d59782325b9386d73fbbb711c3ceaa` |

排队调用和已递送调用计数在本场景观测为零。正值、SMP 和实际 ECS
联合负载尚待独立验证。本模块未使用容器。

# F20 · 系统与 SDK 的 pipe 容量声明

F23 扩大了全局 pipe 对象池。此前宿主审计只能比较 SDK 的声明，三套 SDK
写着同一个值时，审计无法发现它们与系统不一致。系统和 SDK 清单现随
`resource_capacity` 记录两项独立上限，取值与内核共用头文件。现有 SDK
能力字段继续提供给旧消费者。

审计在 `system_pipe_capacity` 报告系统和各 SDK 的声明。新系统的声明与
SDK 不一致返回 1，缺字段且无其他不一致时返回 2。旧系统没有这段时，
系统字段明确标为 `not_declared`，其总体审计仍按原有字段判定。
参见[容量契约](../contracts/resource_capacity.md)。

12 项宿主审计回归覆盖三套 SDK 彼此相符却与系统不符、SDK 两处声明不一致、
新系统字段不全及旧系统的兼容路径。F01–F09 既有扩展系统、普通 SDK 和 GNU
SDK 清单复查仍为 `consistent`，系统 pipe 字段显示 `not_declared`。
FD32/256/512 容量、混合 profile 与 F23 pipe 宿主夹具均通过。F23 另通过
ASan/UBSan，环境的 ptrace 限制阻止了 LeakSanitizer。

首轮 CI 在 GNU SDK 的 terminal-support 构建失败。相同错误在
`tests/glibc_terminal_host.py` 重现：native 和 glibc 各有一个
`resource_capacity.h`，两个头共用 include guard。新版把 pipe 常量移入独立
的共享头，原有两种容量头可继续各自使用。修复后 terminal 宿主回归通过。

容量审计只核验构建声明。完整 SDK 和客体的运行结果另记于 CI。

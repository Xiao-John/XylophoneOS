# F20 · 区分未配置预算与无效域回包

F20 SDK 收集器曾接受 `sys87` 的成功回包，即使 `domain_id` 为零却附带
域 owner、激活标志、限制或聚合用量。现在按[进程树预算契约](../contracts/process_tree_budget.md#observation-and-errors)
校验 v1 域形状。无域时保留调用者归因，域字段必须清零。有域时要求非零
owner 和激活标志，零限制或零用量仍可观测。矛盾回包的 `budget.state()` 为
`malformed_response`，`result()` 保留原始查询结果，其他独立字段照常采集。

在基线 `601a1b6c` 上，新增宿主断言复现了无域却包含 owner 的回包被误报为
`observed`。使用 GCC 14.2.0 复验，F20 夹具的普通和 ASan/UBSan 构建均通过，
覆盖六种矛盾回包以及合法无域和有域形状。当前宿主的 LeakSanitizer 无法运行，
ASan/UBSan 复验关闭了泄漏检测。sys90 的 7 项宿主检查在普通和 ASan/UBSan
模式均通过，容量审计的 12 项宿主测试也通过。本轮验证宿主；客体未运行。

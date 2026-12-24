# 开放 PR 组合验收

2026-12-24。来源与整合说明见 [工作记录](../../work_log/843da2ca_open_pr_merge_20261224.md)。

`source_prs.json` 保留初始 29 项 PR 的精确 head；`host.json` 记录主机检查及初次调用/平台限制。
各客体 JSON 为实际报告的路径脱敏派生版本，原件指纹与转换规则见 `derivation.json`。
`systems.json` 和 `rebuilt_packages.json` 绑定实际系统、SDK、SQLite XPK 与七补丁 Vim ELF。
平铺 `manifest.json` 绑定本目录全部材料。组合 CI 的精确提交、结果和客体归档见
[整合 PR 的检查](https://github.com/Xiao-John/XylophoneOS/pull/698/checks)。

全仓报告检查另有 12 个既有目录不符合当前清单格式；这些目录相对本轮主线基线没有变化，
本轮新增的 23 个原 PR 报告目录、352 个文件已逐字核验。具体结果及未重跑范围见 `limitations.json`。

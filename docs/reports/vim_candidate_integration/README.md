# Vim 候选主线整合证据

系统由提交 `7466da9e9901755a84065d791177d3301b96275d` 构建。
`system_inputs.json` 记录 2845 份提交输入与 353 份产物的逐项核对结果。
`terminal.json` 是去除宿主命令数组的派生报告，来源与规则见 `derivation.json`。
`parentheses.json` 记录新旧镜像间 7 项包恢复兼容检查。

`vim_initial.json` 记录旧候选完成安装后在终端查询阶段等待超过 120 秒的失败。
原现场未采集线程快照。宿主回归使用锁定上游的真实输入循环，独立复现负超时，
`wait_regression.log` 记录两组旧代码对照及 9 组修复后用例。
`vim_build.json` 记录重新完整编译的候选、7 份端口补丁和匹配的历史 SDK/profile。
`vim_fixed.json` 记录新候选 5 项客体检查全部通过，包括安装、修改声明、交互保存、
冷启动数据库与 runtime、2461 个受管文件的离线哈希回读。
`vim_session.json` 保存声明、编辑、数据库和 runtime 的完整串口片段，编码规则见派生记录。
`wait_ubsan.log` 记录开启优化和未定义行为检测后的同组宿主回归。
`host_checks.json` 列出其余宿主回归和未运行的回环网络客体。

本目录的字节校验入口为 `manifest.json`。本轮测试细节、构建命令及适用范围见
[整合工作记录](../../work_log/c6246337_vim_candidate_integration.md)。

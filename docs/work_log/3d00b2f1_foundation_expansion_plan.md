# 3d00b2f1 · 通用底座扩充路标

基线为主线 `78c772ad`。按维护者实际可用的 4 vCPU、8 GiB RAM、40 GiB
ECS，以及 Ubuntu 22.04 可运行 gnome-wechat 的观察，建立
[通用底座路线](../plans/foundation_expansion.md)。记录 F20–F31 范围、
F10–F18 消费者路径、并行占用与磁盘预算。总账增加查找入口。

本 PR 是规划交付，未改动源码、ABI、构建策略或历史证据。使用
`git diff --cached --check`、公共路径扫描，另从基线树逐条核对新增相对链接。
构建、客体、容器及 ECS 验收未运行。下一步从 F20 已有只读观测入口提取可复用模块，
再据同一 ECS 的可复现实测调节容量目标。

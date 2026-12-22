# a776fba0 F05 生效容量查询与满额进程生命周期

## 范围与设计

基线 `3c5ffdfa5fa48499618962b728dfd6a0d7e97cb8`。前轮按需稳定对象、单调不复用
PID/TID 与累计树预算已存在，本轮保留它们，补齐运行内核容量可观察性和真实客体
声明上限验收。每模块独立 PR；不改 `docs/state.md`，由合并者更新全局状态。

sys21 mode 1 新增 64 字节版本化只读快照，普通进程只能取得系统声明上限与自身
身份、映像代次、页/线程用量。原 mode 0 的 supervisor 权限和 16 字节布局不变。
新增机制理由是 SDK 默认值不能代表实际运行内核；查询不授予资源、不查询其他
主体、不绕过 sys87 树预算或服务配额。拒绝格式错误、保留字段、第三参数和不可写
范围，使用既有 COW copyout 原子发布。native/glibc 头、包装器及 SDK 清单同步。
旧内核可能忽略 mode，两包装器校验完整响应，失败保留调用者输出。

## 实现与验证

- 生产变更：`tasks.cpp` 的 sys21 显式分支；共享 `resource_limits.h` 和 process ABI；
  native SDK 与 glibc C 接口、安装列表、构建输入和资源清单。
- 宿主夹具提取真实分配/查询/查找/回收分支，新增普通调用者边界、格式错误零写、
  旧接口权限、PID 槽复用与 signed-id 溢出拒绝；保留64进程/256线程及OOM回滚检查。
- SDK 夹具模拟旧内核16字节回复，确认新包装器不会误判能力可用；C接口实际编译。
- 客体夹具从运行内核查询上限，填满实际运行进程，三次额外准入均须拒绝且不改变
  进程/完成记录/可用页；回收重用后的旧PID拒绝，全部退出后精确恢复。

命令：`python3 tests/task_capacity_host.py --output build/f05_host_final` 与
`python3 tests/task_capacity_host.py --sanitize --output build/f05_host_sanitize`。
两次各10组通过，SDK兼容夹具和C头编译通过；ASan/UBSan通过、LSan未运行。
[公开宿主证据](../reports/f05_capacity_host_20261129/README.md) 保留原输出与实际源绑定。
文档链接2562项、ABI登记79项与 `git diff --check` 通过；完整文档历史来源
检查因拉取历史Git对象未完成，不记为通过。

## 客体验收入口和边界

首次记录时客体未运行；随后以冻结生产提交 `e02f0803` 执行完整链：以本分支
构建普通系统和匹配SDK；`scripts/build_task_capacity_probe.py --sdk <system>/sdk
--output <capacity-supervisor>`；再次使用 `build.py --dynamic-terminal-supervisor`
封存该入口；`tests/task_capacity_guest.py --system <candidate> --output <new-evidence>`。
普通系统build `f1a86ea0e71f918b` 和显式supervisor系统build `011fddd20d76ca60`
通过。QEMU guest实际填满64系统进程（58新子进程+基线6），三次超限失败
原子、旧PID拒绝与精确回收均通过；并行12子进程+32线程组合、48独立文件与
FD255回归亦通过。[公开guest证据](../reports/f05_capacity_guest_20261129/README.md)
保留真实输入、原始runner输出和串口。新增文档提交不改绑原生产资格。
新查询不证明全部进程树预算或SMP/物理硬件资格；旧冻结发行与报告不改绑。

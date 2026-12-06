# F28 trusted launcher application root budgets

2026-12-06。仅有 sys84 认证全祖先身份还不够：未设置预算的普通应用先 fork，
后代再各自建立首域，会从服务的无域公共组切换到互不相干的新域。本模块在可信
supervisor 启动普通应用时先建立不可抹除的根，保留网络策略在用户态。

## 完成范围

- 新 `application_budget.hpp` 为已有 `spawn_options.prepare_child` 的纯用户态
  composer，使用既有 `set_process_budget`，不改内核或公共 wire/编号。
- supervisor 三个入口统一安装：全部 `launch_file` 模式，legacy exec/spawn
  boot image，desktop 内置 image。包括 exec-driver/exd 的普通程序启动，
  不保留可用命令别名逃开根预算的路径。
- 默认16进程、128线程、4×`process_max_pages`（262144页）、32 IPC对象、2名称、
  16管道。进程/线程/管道按较小 system profile 裁剪；支持真实 GCC→cc1/as 的
  小型后台编译及多窗口/PCM 客户端。额度是上限，不是内存或全局对象预留。
- 根在映射后、首次 start 前设置；先执行根预算 callback，再执行原权限/终端
  prepare 和桌面 admission。原 grant/delegate 选项在 building 阶段的语义不变。
  不增加创建/设备/桌面权限。专门服务/device bootstrap 与维护流程独立。
- 根预算失败不回退；后续 hook/start 失败由原 loader abort，桌面使用原 revoke
  清理。fork/spawn/exec 沿用内核的全祖先继承，子域不能换取新根额度。

## 定向验证

```sh
python3 tests/application_budget_host.py --output "$XOS_APPLICATION_BUDGET_EVIDENCE"
```

GCC14.2、ASan/UBSan **PASS**，两个必要行为组。实际链接生产 `loader/load.cpp`、
ELF mapper、Files client、text/TLS 实现，并提取未改写的 supervisor 原 prepare
回调和 `desktop_launch` composer。边界仅模拟 syscall、终端服务与桌面RPC。

1. 真正的 image/buffer loader先映射，再设根，然后 start。普通无创建权、
   inherit-create、terminal、legacy grant、desktop 各模式保持原授权差异。
2. 预算 resources/denied/invalid 后不调用后续授权或桌面钩子、不 start、不重试；
   后续权限、terminal、desktop 或 start 失败，真实 loader 发起 abort；已取得
   桌面准入的 start 失败还执行原 revoke。

测试仅检查此启动事务，不把模拟 syscall 的域回收标为真实内核证据。
`git diff --check` 与公开路径检查 **PASS**。报告和对象位于源码树外。

## 阶段衔接

本独立模块 guest **not_run**。最终同源组合镜像执行新默认根下的网络家族额度、
无关根继续通信与释放恢复，以及 shared Mobius/输入/PCM 与 native GCC后台编译。
已有 process-budget 自限制探针若由 exec-driver 启动，其入口已拥有根，应查询根
并让后代测试进一步收紧，不能把重复 self-set 的 state 错误当作内核失效。
完整 stage 的客体通过单独记录，不复用旧资格。

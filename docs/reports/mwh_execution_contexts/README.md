# F13-A 受控执行上下文客体回执

源码 `7ddbd9e3d2444cf1206e2c489e395f0c3aa16f03`，整合 main `6abe8c7f`。
单一系统 build `7cbdbffa1d691357` 绑定实际 SDK、ISO、输入与夹具摘要；详见各 JSON。
本地 QEMU 11.1.2、GCC 16.2.0、Binutils 2.47.20260726。固定 QEMU 11.1.3 由 PR CI另验。

- `static_1`：23项，含旧单线程矩阵、100轮旧profile、100轮双上下文、额度/失败原子性、
  TLS/FPU/栈隔离、主线程先退出、预留显式及自动回滚、代理/控制者死亡、超时、撤销、
  整组退出23、最后线程退出-17。每个场景资源回到启动基线；100轮内部逐轮复核。
- `static_4`：18项，含全部新生命周期组；观察到CPU 0/2/3真实陷入、3→0、3→2、0→3
  远程恢复。线程按进程group在单个CPU执行，未验证同进程跨核同时执行。
- `dynamic_1`、`dynamic_4`：各7项，原生MWH执行未修改Ubuntu解释器/libc的true、echo、
  动态VM探针及坏ELF/路径拒绝/复用回归；这些消费者仍为单线程profile。
- 生产请求状态与wire布局host检查通过ASan/UBSan。

`first_new_revoke_failure` 保留本轮新增测试的首个失败：撤销请求误带token，被shape
检查拒绝，broker输出`F11_FAIL active group termination`。修正测试请求后重新构建、
完整运行四组；未修改该失败结果。JSON仅格式整理及错误中checkout路径脱敏；serial
字节保持，原始文件摘要见`provenance.json`，公开文件由平铺manifest索引。

未验：128个活上下文、物理分配失败注入、同进程跨核并行、Linux clone/futex/robust
线程生命周期、信号/fork/exec、完整COW/pager组合、微信与桌面。工作记录见
[实现与后续](../../work_log/0de835ab_mwh_execution_contexts.md)。

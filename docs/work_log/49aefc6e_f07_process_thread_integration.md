# 49aefc6e F07 与进程线程容量整合宿主验证

## 范围与分支边界

按本组并行交付指令，单独准备 F07 整合分支；生产基线为 F05
`e02f0803`、F06 `cae40ac2` 及其空页表回收修复 `0298e2b1`。
在这一基线上移植原 F07 `12f17fc1`、`4f791acf`、`e943c849`、
`4c7394ab`、`fdac69b9` 的完整改动。F08 的 FD 构建选项不进入本分支。
`docs/state.md` 由汇总者统一维护，旧冻结报告保持原字节。

冲突解决保留 sys21 mode 1 的调用者范围容量查询、sys52 mode 2 的
128 线程高地址区，以及 F07 sys67 operation 6 的独立容量查询。
glibc SDK 同时安装资源限制、线程及 VM 查询头；清单同时保存三组接口。
真实 PTE fixture 将容量查询与线程回收连接到同一份进程 VMA map，
重置进程时同步清空 ledger。线程回收的生产修复仍来自 F06；F07 不复制
另一个实现，也不改变高地址线程区权限判断。

## 实际检查

固定源提交 `b13e07ae3891fb3f53c97730df38cb71137fe833`，树对象
`8dd186fb923e85793601b912ea1736358658c45b`。使用宿主 GCC/G++ 14.2.0：

```sh
python3 tests/foundation_vma_capacity_host.py --output build/f07_integration_host
python3 tests/task_capacity_host.py --output build/f07_task_integration_host --sanitize
```

VMA runner 的 24 个阶段全部通过。四种编译配置的普通/ASan/UBSan 运行完成
192,000 次独立模型操作；同轮还执行真实 COW 输出、生命周期、私有 FAT 工具
快照与缓存失效检查。进程/线程 runner 的 12 项检查通过，包括容量查询旧接口
兼容、超过八进程的耗尽回收、完整任务列表、分配失败事务回滚，以及 128 线程
高地址区与 VMA 冲突拒绝。生产线程回收的真实页表回归确认空 PT/PD/PDPT 回收，
同时保留活 sibling、image、anonymous、COW 引用和 guard ledger。

公开证据位于 `docs/reports/f07_integration_host_20261129/`。
源文件摘要保持原值；仅将宿主工作区和临时目录替换为命令参数，转换记录保存
原件和公开派生字节摘要。目录采用平铺根清单。ASan/UBSan 通过；LeakSanitizer
按 runner 原声明未运行，不扩大资格。

## 未验项与下一步

此整合树未构建目标 system、未运行 QEMU、未重建 GNU runtime。
原 F07 512/1024 客体证据仅适用于它原先记录的源提交，不能转移为本树资格。
汇总者可以将此差异映射到已合入 F05/F06 的主线，再与其他模块汇总后进行
精确源码绑定的整机验收。F08 必须从本分支另建分支，保持单模块 PR 边界。

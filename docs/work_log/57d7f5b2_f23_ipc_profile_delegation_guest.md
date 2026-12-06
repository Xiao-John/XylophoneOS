# 57d7f5b2 · F23 扩容 IPC 委派客体验收

认领独立 IPC profile 委派 fixture、builder、runner 及本记录和公开证据。
复用 sys88 action30 与现有 consent wire，无生产 ABI 修改。默认/扩展发送者和
接收者的四类委派、满额拒绝保留许可、释放一槽后重试、回执与局部释放分别验收。
Files 线独立处理文件对象客体；共享 state 由主协调者汇总。
源码实占上限128 MiB、宿主产物256 MiB，系统构建与客体由主协调者安排
单个512 MiB限额卷串行执行，零容器。认领时尚未运行验收，实际结果见下节。

## 实际验收

源码 `71299ab2` 重建普通系统与独立 native SDK，2604 项系统源码在运行前后
逐项核对。1 vCPU、512 MiB QEMU 客体连续两轮，每轮执行发送者8/16与接收者
8/16的四种组合，各含endpoint、notification、wait-set、grant四类委派；另执行
既有默认配额的security、exec、exit、recover四模式，共16次驱动执行。
接收者先填满实际额度，委派resources拒绝保留同一许可；归还一槽后原许可重试
成功，成功后重放拒绝，finish一次，局部释放后旧引用拒绝且原发送者仍能关闭对象。
每场景直接ipc-info观察对象池、映射和排队/交付/backing/mapped pages回基线，
空闲页、任务、完成项也逐次恢复。该接口不暴露private handle表总数，句柄额度
通过实际操作验证。首轮 `8c94e0c1` 尚无直接IPC采样，独立保留原结果。

[报告与串口](../reports/f23_ipc_profile_delegation_20261206/manifest.json)是路径
归一化派生报告和无损压缩串口，原始28项回执逐项哈希保存；512 MiB硬限额卷
串行构建，最终卸载回收。实际命令：

```sh
python3 scripts/build.py --output-dir "$XOS_SYSTEM"
python3 scripts/build_ipc_profile_delegation_probe.py --sdk "$XOS_SYSTEM/sdk" --output "$XOS_FIXTURE"
python3 tests/ipc_profile_delegation_guest.py --system "$XOS_SYSTEM" --fixture "$XOS_FIXTURE" --output "$XOS_REPORT" --serial-only --repeat 2
```

宿主Python语法、独立fixture交叉编译通过。真实copyout分配失败、SMP、旧内核、
WebKit/Net2运行组合及pthread取消未运行。无新增生产代码或ABI；下一步可围绕
跨页/只读请求和调用方组合分别建立客体证据。

整合实际主线 `5e1adf4f` 后，新增内容仅 MWH 设计文档；客体系统清单的2604项
源码再次逐项核对一致，测试fixture/runner与helper均保持原字节。本次为输入等价
核验，未新增客体运行。

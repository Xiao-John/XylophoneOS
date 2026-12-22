# MWH F13-C8 · futex 条件更新与双队列唤醒

本地执行源 `39f48ed9997b36bdb48cdb6cbedca68e19e963e6`。CI 执行合并树
`3019f646aec63f80857335c85f1b3daca089f9ef`，与执行源 Git 树一致。
系统与 SDK build 均为 `a2b810c1fff9b36c`，两端的 SDK 清单和探针 ELF 分别绑定到对应报告。
[CI 运行](https://github.com/Xiao-John/XylophoneOS/actions/runs/48947006956)的归档
`16605616646` 经 SHA-256 与 ZIP CRC 核对。原始归档 SHA-256 为
`d40c5905068ea7ea6596be023dd3a8bcecb42d47140b90f250a5c27b2f9542c0`。

| 环境 | 动态套件 | 原生回归 | 动态基线 空闲页 / 任务 / 完成项 |
|---|---:|---:|---|
| 本地 1 CPU | [19/19](dynamic_1.json) | [12/12](native_1.json) | 129328 / 3 / 1 |
| 本地 4 CPU | [19/19](dynamic_4.json) | [12/12](native_4.json) | 129327 / 3 / 1 |
| CI 1 CPU | [19/19](ci_dynamic_1.json) | [45/45](ci_native_1.json) | 129328 / 3 / 1 |
| CI 4 CPU | [19/19](ci_dynamic_4.json) | [38/38](ci_native_4.json) | 129327 / 3 / 1 |

原生本地为指定的 12 项子集，CI 为完整单核和四核集成矩阵。动态套件含真实
glibc pthread、运行线程与阻塞线程信号、重启、备用栈、两类挂起和 60 秒休眠。
每个用例后检查空闲页、任务、完成项。真实等待由客体记录，不从配置值推断。

## 原生

- 普通单上下文绑定被拒。控制者直接更新被拒。查询检查新版回执和旧版前缀。
- 两个真实队列分别入睡后，坏参数、失效 token 和 CAS 不匹配都不能领取或
  更新。两处上限为零的操作只更新，后续一次领取两人，重复时得到零人。
  同地址两次领取不会重复计算同一人。
- 中断先领取第一人时，事务只能领取剩余一人。串口记录捕获种类、CPU、
  owner 与 TID。见[四核原生串口](ci_native_4.serial.txt)。

## Linux

锁定 glibc 及 loader 的同一探针分别在 XOS 与 Linux 上执行。
[CI Linux 对照](ci_wake_op_linux.txt)和[本地 QEMU Linux 对照](local_wake_op_linux.serial.txt)
各自使用该次单核客体的 ELF。下表中的唤醒数只统计条件更新调用。

| 试验 | 条件更新唤醒人数 | 更新后字值 | 额外核对 |
| --- | ---: | ---: | --- |
| MATCH | 2 | 7 | 只读失败先返回 EFAULT，第一线程收到 SIGUSR1 并重启后重新入队 |
| MISS | 1 | 0 | 另一人由非零 WAKE_BITSET 单独领取 |
| SAME | 2 | 6 | 同地址两次领取，旧式 Linux 计数为 0 和 -1 |
| NEGATIVE | 2 | 2 | 按更新前的负值比较 |
| FIRST_SHARED | 1 | 7 | 第一队列留给普通 shared wake |
| SECOND_SHARED | 1 | 7 | 第二队列留给普通 shared wake |

每组创建十二个不同的线程。客体检查按应用公开的字地址对照实际入队、
broker 返回值、重启 TID 和信号配对。MATCH 的第一个地址在重启前后各入队一次。
另核对运算、回绕、无效操作和无效比较码。原始回执见[动态四核串口](ci_dynamic_4.serial.txt)。
[宿主检查](host.txt)覆盖 4096 种立即数的符号及位移语义、六种比较、
模拟并发改写后的重新计算与 32 次上限。

当前资格限单实例的普通等待和每地址一个活动命名空间。该负载来自微信轨迹中
出现的操作形态，尚未运行微信。完整[许可检查](license.txt)仍报基线 SPDX 缺失。

[线程 SDK 导出检查](sdk_export.json)以相同 Git 源构建独立 C 线程 SDK 并核对
全部清单输入和输出。两套 SDK 的执行域共享头、封装头及 v4 至 v7 描述逐字节或
按字段比对。独立导出没有关联根目录 build/manifest.json，其系统 build 字段为空，
由独立清单摘要标识。此项限导出，未运行独立线程 SDK 客体和 C++ 运行库。

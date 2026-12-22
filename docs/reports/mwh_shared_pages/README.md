# MWH F14-I 至 M 共享页与描述符交接验收

2026-12-22。执行源码 `c177071a130be46c4d3e61637667d1cdc7aa2a65`，系统及 SDK
构建 `b9849cce4fa984b3`。2808 项系统输入按 Git 对象核对。
[本地身份](provenance.json)和[CI 回执](ci_receipt.json)列出镜像、SDK 及工件摘要。
[CI 50958077027](https://github.com/Xiao-John/XylophoneOS/actions/runs/50958077027)
合并提交的树与执行源码一致，两个父提交分别为 #684 和本次实现。每份客体
JSON 均有同前缀的原始串口。CI 原生四核的 83 次远端页更新均首次完成。

| 运行 | 单核原生 | 四核原生 | 单核动态 | 四核动态 |
| --- | --- | --- | --- | --- |
| 本地 | [50](native_1.json) | [43](native_4.json) | [33](dynamic_1.json) | [33](dynamic_4.json) |
| CI | [50](ci_native_1.json) | [43](ci_native_4.json) | [33](ci_dynamic_1.json) | [33](ci_dynamic_4.json) |

本地和 CI 各 159 项通过。单核基线为空闲页 129327、任务 3、完成记录 1，
四核为空闲页 129326、任务 3、完成记录 1。逐案核对基线，另验未绑定时的拒绝。
十一份描述符探针在 Linux 6.12.117 对照中均退出 0，核对 loader、libc、探针
摘要并与单、四核实际执行的 ELF 逐字节比较。CI 另核对 Linux 对照回执和
同一轮两组动态客体的 ELF 摘要。压力模式只用于本系统的区域记录额度。

## 关键观察

- [执行域](../../contracts/mwh_shared_pages.md)校验旧版发现和 v8/192。首次安装
  NONE 的私有页拒绝读写，显式改为只读后初始化字及末尾零填正确。共享页
  在不同地址立即可见。源地址重建后旧视图存活。另测写、读、执行三种故障
  与撤销。两套本地线程容量用例各清理 125 个工作线程。
- [内存文件和匿名管道](../../contracts/mwh_linux_descriptors.md)覆盖封印、关闭
  原 FD 后存活、40 次重用和 4096 字节原子写。四个管道工作线程覆盖阻塞、
  唤醒、中断与重启。联合场景通过一次 SCM_RIGHTS 交接 memfd、eventfd 及管道
  读端，验证旧 FD 复用、双向共享写、计数和 EPOLLET 与 ONESHOT 重装。
- 区域耗尽时建立了 491 个额外别名。中页降权和解除映射均两次返回资源不足，
  原内容及可写权限保持。释放部分别名后同样操作成功，退出时仍存 490 个视图，
  随实例全部回收。各组动态串口均经损坏反例回放。
- [宿主测试](host.txt)在 ASan/UBSan 下覆盖 55 项线程、7 项内存文件、6 项管道
  和 10 项 epoll 等。修复前注入最后一页回收失败时，普通返回和 SIGPIPE 恢复
  先于附件释放，普通读取丢弃附件也会错误完成。修复后这三条失败路径均在恢复
  前终止。[页表和应答测试](tlb_host.txt)另检验跨核失败回滚和引用计数。
- [许可证扫描](license.txt)终止于既有 tests/f25_wait_handshake_model.py
  缺少 Apache-2.0 标识。跨实例通信、进程间共享 futex 和微信桌面均未验收。

## 复测入口

使用系统构建输出及两份锁定输入运行
[原生](../../../tests/mwh_execution_domain_guest.py)与
[动态](../../../tests/mwh_dynamic_guest.py)脚本。单核原生执行完整组，
四核原生增加 `--integration`。动态两组均启用
`--signals --async-signals --thread-capacity`，对串口运行
[描述符回放](../../../tests/mwh_descriptor_output_test.py)。
具体命令及版本约束见[工作流](../../../.github/workflows/mwh_f12_runtime.yml)。

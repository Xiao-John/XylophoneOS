# MWH 四核活跃地址空间回归与同步等待验收

2026-12-13 从 #656 的 `2efec686` 继续。上次 CI 在四核 live_vm_unmap_fault
只看到远端动作 8、9，缺失 7。保留真实心跳、跨核操作和缺页验证，复验 Linux
同步领取、超时与信号晚到。

## 分工

主 agent 负责分支、整合、Linux 消费者、文档、证据、构建与客体。
vm_coverage 负责原生 live_vm 夹具、domain_probe.cpp 和原生客体 runner。
signal_semantics 只读复核同步等待和线程消费者，process_lifetime 只读核对
进程生命周期与授权边界。公共 ABI 无新增分配。全组使用原 MWH 工作区，串行构建。

复核后扩展分工。signal_semantics 独占 tests/mwh_linux_threads_host.py，
vm_coverage 另负责 tests/fixtures/mwh/sigwait_probe.c，主 agent 负责
linux_threads.cpp 与动态运行器。process_lifetime 仅在隔离暂存区准备
F14 打开文件描述和 broker 的补丁，交接见 beb494b7。

## 修改

三个故障场景各增加三轮同址 R 映射、读回、改为 RW、跨核写入并读回、
解除映射。保留原始故障终态、心跳和每例要求实际远端 7、8、9 的断言。
宿主新增用例在旧版复现主线程已屏蔽并等待 SIG_IGN、未屏蔽的同伴调用
kill(1, sig) 却丢信号。按被寻址线程的屏蔽字判断并增加反向用例。
共享挂起项允许别的线程在已超时的唤醒目标被捕获前领取一次，旧现场和
128 字节输出保持原样。宿主 ASan/UBSan、动态输出重放及 ABI 文档检查通过。

## 验收

本地和 [CI](https://github.com/Xiao-John/XylophoneOS/actions/runs/49115167229)
均完成单核原生 45 项、四核原生 38 项，两种配置动态各 21 项。
各自的 Linux 对照使用同一份探针。完整运行身份、旧 CI 跨核记录不足、
重复测试前三轮通过及后两轮移除返回 -3 的现场见
[验收记录](../reports/mwh_live_vm_remote_coverage/README.md)。
另以 4744d49f 跟进失效应答与错误分类。全库许可检查在既有
`tests/f25_wait_handshake_model.py` 缺少 SPDX 处停止。

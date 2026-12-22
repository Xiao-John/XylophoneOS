# MWH F14-E–H 本地 IPC 与信号掩码等待

本组在 F14-A–D 的文件描述符表上接入本地 Unix 通信和带临时掩码的等待。
[接口契约](../../contracts/mwh_linux_descriptors.md)列出额度和失败语义。
执行源码 `74052cae03a58247ff466a9f98230eec007979a8`，系统与 SDK 构建
`2e94cfdaa8cdbaf3`。本地 2799 项系统输入均按 Git 对象复核。
[本地摘要](provenance.json)与[CI 归档身份](ci_receipt.json)分别保留。
[CI 49122997432](https://github.com/Xiao-John/XylophoneOS/actions/runs/49122997432)
使用的合并树与执行源码相同。每份客体报告均附同名前缀的原始串口。

| 套件 | 单核 | 四核 |
| --- | --- | --- |
| 本地动态 | [29/29](dynamic_1.json) | [29/29](dynamic_4.json) |
| CI 动态 | [29/29](ci_dynamic_1.json) | [29/29](ci_dynamic_4.json) |
| CI 原生 | [45/45](ci_native_1.json) | [38/38](ci_native_4.json) |

动态各项的空闲页、任务与完成记录分别回到 `129328/3/1` 和 `129327/3/1`。
CI 四核原生 83 次远端页操作首次成功。原生另检查未绑定的系统调用拒绝。

## 新增观察

- **流式套接字**。TID 2 阻塞后读到数据，TID 3 收到 EINTR，TID 4 交付信号后
  按原指令重启并再次停驻。另核对半关闭、混合就绪、SIGPIPE 和 MSG_NOSIGNAL。
- **消息与附件**。目标收到实例 PID 1、UID/GID 1000，验证同一个文件偏移、
  同一个 eventfd 计数、原 FD 复用和 CLOEXEC。36 批各 8 个丢弃引用共 288 个。
  TID 2 的 recvmsg 实际停驻，另一线程发送后取到消息与附件。
- **有序分组**。验证短读丢尾、窥读、截断长度和空包附件。对空包及单字节包，
  零长 read 保留队首，零容量 recv 消费队首。真实读等待和 EOF 分开检查。
- **临时掩码**。15 次 ppoll、epoll_pwait 和 epoll_pwait2 调用，覆盖尺寸错误、
  非法时间、即时就绪、两个至少 40 ms 的超时与原始 ppoll 剩余时间。两次
  已待决信号和一次停驻后信号打断等待。最后一例在临时屏蔽期间收到信号，
  超时恢复原掩码后先递送处理函数，再继续应用。四次递送和返回成对匹配，
  同时核验 handler 的当前掩码与帧中原掩码。

八个描述符探针均用锁定的 Ubuntu glibc 和 loader 运行。本地 Linux 6.12.117
对照与两套本地动态客体的 ELF 逐字节核对，输出见 `linux_*.serial.txt`。
CI 单核 Linux 对照见 `ci_*_linux.txt`，其 ELF 摘要与 CI 两套动态客体各自相符。
[回放](../../../tests/mwh_descriptor_output_test.py)逐份检查四套动态串口，
包括损坏应用输出或调换停驻、唤醒、信号和调用次序的反例。

[宿主回执](host.txt)包括 51 组线程、8 组 epoll、5 组套接字、6 组消息、
5 组分组、3 组文件描述和 3 组 eventfd 的 ASan/UBSan 检查，另有帧和页更新。
开发时第一次扩大线程测试后，宿主 ASan 在 main 入口耗尽栈。将两类测试夹具的
描述表移到独立堆对象，保留编译选项及 sanitizer 后重新通过。
[许可证扫描](license.txt)在既有 `tests/f25_wait_handshake_model.py` 缺少
Apache-2.0 标识处中止。

范围为同一受控进程里的本地通信。没有覆盖独立实例之间的 IPC、真实微信进程树
或桌面交互。附件控制区不足时按整批截断，和 Linux 的部分交付有差异。

## 本地四核首次运行

[首次报告](pressure_failure.json)在通过 24 项后中断。
[原始串口](pressure_failure.serial.txt)显示线程容量探针创建第 115 号工作线程时
返回 11。页保护的远端失效应答耗时 10,249,807 ns，超出 10 ms，操作和
重试都返回资源不足，随后两次移除同页也失败。旧代理在这条回滚路径上
未检查移除结果。保留失败并在相同源码和镜像上重跑完整四核组，29 项通过。
后续共享页分支处理私有栈页首次发布权限和回滚失败，另行验证。

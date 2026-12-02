# ee03830a · F23 GNU spawn 描述符容量

GNU `posix_spawn` 发送和接收按实际配置处理描述符快照。只读 `.xos.fd` v1
声明接收能力，loader 从已批准且保持 pin 的 ELF 校验记录。旧的 `.xos.exec` v3
和 24 字节描述符保持，未声明扩展能力的目标可接收 32 项，超额在创建子进程前
返回 `ENOTSUP`。启动区不足返回 `E2BIG`，失败保留父进程和 PID 输出。

`6faa5502` 的普通原生系统和对应静态 GNU SDK 在 256 和 512 档通过客体验收。
在合并 Files 容量主线后的 `b39d495a` 上重新构建普通系统和 GNU 共享运行时，
256 和 512 档均通过真实批准应用的 `posix_spawn`。测试覆盖 32、33、满额及
最高 FD，真实管道数据和 EOF、CLOEXEC、共享 Files 偏移、失败后重试及回收。
冻结的旧 GNU CRT 在 256 档接收 32 项，超额返回 `ENOTSUP`。

四套系统在运行结束后各自恢复空闲页、任务、完成项、IPC 和 Files 基线。
构建、QEMU 和签名校验以独立 4 GiB 限额盘串行运行，未使用容器。组合构建的
源码各校验 2581 项。当前证据覆盖运行中 GNU 程序直接调用 `posix_spawn`，
`dynamic-run` 外部控制器的继承描述符容量继续按其自身契约。
[报告与串口](../reports/f23_gnu_spawn_fd_20261202/manifest.json)

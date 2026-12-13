# MWH 的 Linux 文件描述符与就绪等待

适用于当前 x86-64 动态实例。Linux 文件描述符表、等待者与订阅由同一个
用户态 broker 串行维护。底层文件访问仍使用该实例的 Files 会话，控制台使用
继承的原生输出流。内核接口沿用 sys128。实现入口为
[broker.cpp](../../src/user/mwh/broker.cpp)、
[linux_descriptors.hpp](../../src/user/mwh/linux_descriptors.hpp) 和
[linux_threads.cpp](../../src/user/mwh/linux_threads.cpp)。

## 槽位与打开文件描述

每实例 256 个槽位和 256 个打开文件描述。关闭释放槽位，复用递增 64 位
generation。每次独立打开取得新的 32 位身份，二者均拒绝回绕。槽位耗尽
返回 EMFILE，有空槽但描述池已满返回 ENFILE。所有别名共享打开文件描述中的
偏移和 O_NONBLOCK，各自保留 FD_CLOEXEC。用于 fstat 的身份是实例内合成值，
同一路径重新打开可得到不同值。仍须独立考虑原生服务的句柄上限。

| Linux 调用 | 本组行为 |
| --- | --- |
| dup、dup2、dup3 | 最低空槽或指定位置。dup2 同槽先检查源，dup3 同槽拒绝。替换先保留源再释放旧描述 |
| fcntl | F_DUPFD、F_DUPFD_CLOEXEC、F_GETFD、F_SETFD、F_GETFL、F_SETFL。后者只允许变更 O_NONBLOCK |
| openat、read、pread64、lseek | 私有根内只读文件，偏移 0 至 2³²−1，read 按实际成功字节推进，pread64 独立定位 |
| close、fstat、newfstatat、mmap | 按打开文件描述识别。最后引用释放其唯一 Files 引用。私有映射仍按建立时拷贝 |
| write、writev | stdout/stderr 别名指向原生流。遵守原生 256 字节短写，内部启动通道不作为 Linux 输入暴露 |

约定参照 [dup(2)](https://man7.org/linux/man-pages/man2/dup.2.html)
与 [F_SETFL](https://man7.org/linux/man-pages/man2/F_SETFL.2const.html)。
这里验证同一进程内的多个线程。fork 继承、exec 关闭及持久化目录仍待验收。

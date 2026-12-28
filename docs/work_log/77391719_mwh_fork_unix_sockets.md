# 77391719 MWH 继承本地流与有序分组套接字

2026-12-27。基于 `b151c41d`，本轮接续[单线程进程](95a3c54b_mwh_linux_processes.md)
和[独立 Linux 对照](3cd23d43_mwh_process_linux_control.md)。使用原有 sys128 和
F13-D1 的受控进程实现。具体行为见[进程契约](../contracts/mwh_linux_processes.md)
和[描述符契约](../contracts/mwh_linux_descriptors.md)。

## 行为与范围

- [描述符表](../../src/user/mwh/linux_descriptors.hpp)在修改目标槽位前检查整张表。
  AF_UNIX 的 SOCK_STREAM 和 SOCK_SEQPACKET 使用与父进程相同的打开文件描述、
  双向队列和附件。每个 FD 独立保留 CLOEXEC，O_NONBLOCK 随打开文件描述共享。
  对端已经关闭的存活端也可继承。虚拟显示端点从未连接时起拒绝继承。
- [端点](../../src/user/mwh/linux_socket.hpp)和[系统调用处理](../../src/user/mwh/linux_threads.cpp)
  在创建 socketpair 时固定 SO_PEERCRED。子进程查询继承端点得到父进程身份，
  查询自己新建的端点得到自己的身份。收发、半关闭、最后引用释放沿用 broker
  的逐绑定就绪复查，在等待者自己的描述符表中完成操作。
- [消息处理](../../src/user/mwh/linux_message.hpp)允许排队及跨进程交付普通文件、
  管道端点和 eventfd，接收方按自己的槽位分配别名。memfd 源页属于单个
  [执行域绑定](../contracts/mwh_shared_pages.md)。即使原 FD 已经关闭，任一方向
  仍有 memfd 附件也会使 fork 返回 EOPNOTSUPP。只要其他进程还持有任一端，
  同一对套接字发送含 memfd 的批次便在等待队列空间前返回 EOPNOTSUPP。
  其他进程关闭全部别名或退出后，同一对套接字可恢复本地传递。

## 快照与重放

从基线提取 Makefile、VERSION、LICENSE、NOTICE、src、scripts、tests、config、
licenses，叠加上面四个实现文件和下面五个测试文件。按系统清单核对全部 3201
个源码输入，与基线相比恰有这九项变化。并行 X11 的 PutImage 改动由
[独立记录](ccfd15b4_mwh_x11_zpixmap_putimage.md)覆盖。宿主为 macOS 27.3 arm64，
Python 3.12.15、Apple Clang 21.0.0、x86_64-elf GCC 16.2.0、GNU ld 2.47.20260726、
QEMU 11.1.2 TCG。XOS 使用 512 MiB 内存和临时 FAT32 工作盘。Ubuntu 使用
384 MiB 内存和独立 initramfs。两者均以单核和四核分别启动。

[进程入口](../../tests/fixtures/mwh/process_probe.c)包含[套接字夹具](../../tests/fixtures/mwh/process_sockets.h)。
[宿主](../../tests/mwh_linux_process_host.py)覆盖引用与拒绝回退。
[XOS 运行器](../../tests/mwh_linux_process_guest.py)逐例确认实际进程与线程号、停驻的系统调用、
对应唤醒、回收状态和原生资源。每档[Ubuntu 运行器](../../tests/mwh_process_linux_control.py)
启动前后重放对应的 XOS 串口，并在 Linux 内核客体中校验相同探针、解释器和 libc 的摘要。
RUNTIME 和 HEADERS 沿用进程记录的两份 Ubuntu 输入，BOOT 采用独立 Linux 对照中的
锁定内核与 BusyBox。OUT 是新输出目录。

```sh
python3 -B scripts/build.py --quiet-demos-on-launch
for test in tests/mwh*host*.py; do
  python3 -B "$test" --sanitize
done
python3 -B tests/mwh_linux_process_host.py
for test in tests/mwh_inputs_test.py tests/mwh_linux_roles_test.py tests/mwh_linux_trace_test.py; do
  python3 -B "$test"
done
c++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined \
  -Isrc/shared/include -Isrc/user/include tests/mwh_process_profile_host.cpp -o "$OUT/profile_host"
"$OUT/profile_host"
c++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined \
  -Isrc/shared/include tests/mwh_execution_domain_table_test.cpp -o "$OUT/table_host"
"$OUT/table_host"
export XOS_QMP_TRANSPORT=pipe
for n in 1 4; do
  python3 -B tests/mwh_linux_process_guest.py --system build --inputs "$RUNTIME" \
    --thread-inputs "$HEADERS" --cpus "$n" --output "$OUT/g$n"
  python3 -B tests/mwh_process_linux_control.py --guest "$OUT/g$n" --inputs "$RUNTIME" \
    --kernel "$BOOT/vmlinuz" --busybox "$BOOT/busybox" --output "$OUT/g$n-control"
done
```

13 个宿主入口通过 ASan 和 UBSan。进程入口还通过普通构建，五组测试包含
66 轮交替分组和流式端点复用、已关闭对端、阻塞引用、未消费附件释放、显示套接字
的连接前后和别名拒绝。输入、角色、跟踪三组 Python 单元测试共六例通过。
受控进程回执拒绝旧内核及 1632 个单比特变体，执行域表检查得到
`binding=104 table=1680`。
另在临时宿主夹具中运行 256 轮，三个子进程逐一关闭各端及别名，混合 eventfd 和
memfd 的批次仅在最后一份其他进程别名消失后获准发送。该夹具仅用于交叉检查。

| 最终构建输入与产物 | SHA-256 |
| --- | --- |
| 系统源码 | `15f43341875a9076efba8833778bee3ea0e94e441c48f89c946f20fb6857099d` |
| 系统清单 | `2452d4f05d5bdab954dc0a5a123bb87ad2594b3a4d4061e3c18adbcfa1988276` |
| XOS ISO | `3cb2dfde5a3596f774a0b14c430d4c76915198cb68af86f113898984f0a8a8c7` |
| SDK 清单 | `eb5749497832fce786d42fad09698da464fb77d62eb3a61902eca14fb43276f9` |
| 原生 MWH | `5a6f72f95472b77025fad4af71d4ec3a59e456f9284c2804671eb26bff277723` |
| Linux 进程探针 | `b1bcd45e9c2099fd55d9ba836f149143dfa1d914c09f0f60bce96b53d0914156` |

## 实测结果

[公开记录及离线重放](../reports/mwh_fork_unix_sockets_1227/README.md)包含同一构建的
两档串口、逐项结果和输入清单。两档分别通过 XOS 18/18、Ubuntu 10/10。
每档 XOS 创建 20 个子进程，领取 19 个结果，另一个随父进程退出回收。
每条命令结束后资源均回到基线，单核空闲页 129436，四核 129435，
均为两个任务和零条完成记录。未支持调用仅出现已有的 rseq (334)。

| 模式 | 验收行为 | 运行环境 |
| --- | --- | --- |
| stream | 子进程继承及自行创建的凭据、独立 CLOEXEC、共享 NONBLOCK、父 poll、子 recv、半关闭后的反向发送、退出唤醒父进程读 EOF | XOS 与 Ubuntu |
| seqpacket | glibc fork 后建立私有 epoll，跨进程唤醒、PEEK 和 TRUNC、截断丢尾、空包及下一包、半关闭和 EPIPE | XOS 与 Ubuntu |
| rights | 先排队再关闭的 eventfd 交给子进程并传回，PEEK 和消费取得独立别名，子进程新建的管道和普通文件也传回父进程 | XOS 与 Ubuntu |
| pressure | 分组占满 2048 字节，父进程 sendmsg 携带计数器停驻，子进程读出整包后唤醒发送并取得附件 | XOS |
| bound | 拒绝直接及排队的 memfd 继承，拒绝满队列上的跨绑定发送，子进程退出后原有端点恢复本地传递 | XOS |

首轮构建 `773e119bf67bb5a9` 两档也通过原矩阵。最终构建补测了子进程创建文件
和管道的传回，并保留未连接显示端点优先返回 ENOTCONN 的顺序。最终串口重放又
分别删除成功标记、删除或重复首个等待和唤醒、修改目标 TID，单核 35 份、
四核 35 份损坏样本均被拒绝。两个 Linux 客体各另拒绝 6 份删除新模式
成功标记或改变退出码的样本。

| vCPU | 原始文件 | SHA-256 |
| --- | --- | --- |
| 1 | XOS 报告 | `8eeed0f600561c8e1b9a09480cc7ad3149ec02fd8742dd25ea5a837eb5c99a57` |
| 1 | XOS 串口 | `b1ce224a7044706d90d6dbc98bd43431fd25a635bd69f9c846405df8435c8c40` |
| 1 | Ubuntu 报告 | `0f77509f10a954d3f14df84e0ffcfd8e453aa81786f1d82a1deec9504dfe0ba0` |
| 1 | Ubuntu 串口 | `1ef3e0f95d4aa1860ed5ed9e0b55e84e667a737b04604f135ffa354be9a1d8ee` |
| 4 | XOS 报告 | `55cc8e986623eb70c7a675c05a20126138ebca019f04288afbed05128c4bb58a` |
| 4 | XOS 串口 | `a0eaf979de87d0eb3138301395e1dca128a45db3dde809e81bd445e182f6332b` |
| 4 | Ubuntu 报告 | `a5ab32de8d52e7d7025aa5820980e724175a282577da880094c2c1279084a5f5` |
| 4 | Ubuntu 串口 | `57d953c0b7edcbcb389a42d6084de27e6b75a799670d1ff02ded4a674c82ce04` |

## 证据校验

`python3 -B tests/report_manifest_check.py` 把本轮目录列为 compliant。全库有 12 个
既有目录合计 19 条清单错误，逐项核对这些清单和校验器与基线 `b151c41d` 字节一致。
按报告 README 的命令独立重放本轮四份公开串口通过。隔离索引相对 `98cc378d`
检查 21 个文件，`git diff --cached --check` 和公开路径扫描通过。两处存疑路径
均已核实为 Linux 客体的 X11 显示地址。仓库源码许可检查覆盖 2638 项，通过。

## 后续

显示套接字继承、epoll 队列继承、memfd 及共享映射跨绑定、跨实例 UNIX IPC 和
execve 替换仍待实现。下一步可独立验证继承 epoll 的共享订阅、最后别名、
边沿与一次性投递在多进程等待中的行为。回滚时结束现有实例后一起替换原生
launcher 与 broker，恢复此前拒绝继承所有套接字的规则。

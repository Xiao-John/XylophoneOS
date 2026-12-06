# F28 glibc TCP connect concurrency

2026-12-06。基线 `762a21e0d841175a8470113d7d5d130d1f3514f6`，分支
`codex/f28-technical-debt`。本次偿还 F28 的运行库并发缺口：一个阻塞 TCP
connect 等待远端建连时，同进程另一条已建立连接不能前进。

## 问题与改动

`xos_net2_socket.c::connect_route` 原先从 OPEN 到全部 STATUS 轮询完成都持有
进程级 `net_lock`，包括每次 1 ms 休眠。另一 socket 的 send/recv/close 需要
同一把锁，可能一直等到 30 秒截止。stream 路径已有轮间解锁，connect 没有。

现在只在已收到完整 OPEN/STATUS 回复、没有未完成 RPC 的轮间释放锁。调用者
继续持有原 FD lease，重取锁后检查原 handle 和 session generation；共享会话
被其它 socket 的失败退休并重建时，返回 `ENETDOWN`，不把旧 STATUS/CANCEL
送到新会话。原绝对 deadline 不刷新；同描述符重复 connect 仍为 `EALREADY`。

重取锁本身超时时不能无锁清理共享状态，返回错误并保留原 route 所有权；外层
释放 lease，后续正常 close/retire/reap 可回收，服务端仍执行 OPEN 的原截止。
此路径不新增取消状态，不自动重放已交付请求。单次正在进行的 IPC 仍串行，
传输失败的原有共享会话退休行为保留。

源码改动限于该生产函数、既有 host fixture，以及
[网络并发契约](../contracts/net_readiness_pages.md#blocking-connect-and-independent-socket-progress)。
没有更改 syscall、Net2 wire 布局、操作号、额度、授权或 libc 公共接口。

## 实际验证

宿主 `cc (Debian 14.2.0-19) 14.2.0`。沿用既有生产桥接回归：

```sh
python3 tests/glibc_net2_socket_host.py
```

**PASS**。runner 以 `-std=gnu11 -O1 -g -Wall -Wextra -Werror` 编译真实
`xos_net2_socket.c`，仅 IPC、时钟与 FD 边界由夹具提供。新增确定性交错覆盖：

- TCP 仍在 connecting 时，另一 socket 的真实 bridge send 成功，同描述符的
  第二次 connect 返回 `EALREADY`；原连接在下一次 STATUS 完成，未退休会话。
- 等待期间替换 FD，STATUS 仍访问原 lease 的 handle；原 FD 和保留别名随后
  分别发送到其真实描述符，未重定向在途 connect。
- 另一 socket 收到损坏响应、退休并重建会话，旧 connect 返回 `ENETDOWN`；
  旧 STATUS/CANCEL 均未发送，清理旧描述符不影响新会话发送。
- 等待跨越原截止时返回 `ETIMEDOUT`，不刷新 deadline、不发送迟到 STATUS。

同一新 fixture 另与 `git show HEAD:src/ports/glibc/sysdeps/xos/xos_net2_socket.c`
导出的基线生产文件编译对照：在慢 connect 中另一 socket 的 send 断言真实失败，
退出码 `-6`；未执行断言之后的场景。对照和正常 runner 的临时产物已自动移除。
`git diff --check` 通过。代码和 fixture 的实际字节由本 Git 提交绑定。

源码树实占约 53 MiB，构建只使用树外临时目录，无容器；提交前余盘约 18 GiB。

## 剩余范围

本轮没有重建 SDK/镜像或运行客体，`guest_qualification=not_run`。实际操作系统
调度下的并行线程和多应用压测留给对应镜像的专项验收。后续可用匹配 SDK 的两个
socket：一条等待无应答 SYN，另一条交换数据，确认修复在客体生效。

F28 的 IPv6、按进程树分配连接预算、全链路混跑和链路恢复资格不由本次 host
桥接回归取得；既有 TCP/UDP 和 DHCP 回执保持原范围。本 PR 是可独立合入的
运行库并发修复，不代表 F28 全阶段完成。

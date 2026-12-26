# ClarkE 的 WebCore 跨进程位图借用

在软件 WebCore 配置中，依次应用 `software_context.patch`、`software_buffers.patch`、
`software_graph.patch`、`shared_memory_xos.patch`、`shared_memory_transfer_xos.patch`。
补丁采用现有的 XOS sys84 端点和 sys88 grant 权限，并以单调时钟限制收发等待。客体夹具通过
sys86 服务名建立端点。编译使用同一 WebCore 生成图和 XOS glibc C/C++ SDK，交叉头沿用
[本地共享页](shared_memory_xos.md)的布置。原生 SDK syscall 实现须参与链接。

## 建立借用

受信启动器必须先确定稳定的生产者和持有者身份。双方各持同一专用通道的发送端与接收端，
并从启动上下文取得对端 PID 与本次交换号。常规 `SharedMemory::allocate` 只提供本地
映射。调用 `allocate_for_xos_transfer` 并创建 WebCore 保护类型的句柄后，生产者可通过
`xos_memory_offer::send` 发布一次借用。持有者创建 `xos_memory_receive_state`，再将
它传给 `xos_memory_loan::receive`，
由原生 `SharedMemory::map` 建立视图，并用同一块内存创建软件 `ShareableBitmap`。
只有读和按选择的写权限会传给持有者。委派及管理权保留在生产者进程。

收发前分别向内核核对两个端点的对端 PID。线上的 32 字节记录携带交换号、grant 编号、
显式长度和授权类型。真实映射由当前进程的内核句柄表检查。已有 ABI 分别完成端点查询
和 grant 委派，信任边界包括由启动器选定、在交接期间维持身份的对端进程，以及通道中
有序、串行的一次交换。消息正文只能选择当前进程获授的 grant。单向端点只能保留一条在途记录，收发会在调用方给出的期限内等待，包括前一条回执
尚待对端读取的情况。通用 WebKit2 IPC 编解码
以及把来自不同授权上下文的匿名引用混入同一通道，仍需单独定义并验收。

2026-11-29 协议 revision2 在 offer 与 mapped 之间增加授权握手：生产者先发送
精确 grant/长度/保护类型，持有者在内核通过 action25 给出仅对该 peer 镜像和
该 grant 的一次许可，返回 authorized；生产者才执行 delegate 并返回 delegated。
持有者以自己的许可 id finish，核对内核收到的 handle 后映射。未消费许可在失败时
结束，已消费但回复丢失时由 finish 回执定位引用并 action24 释放。进程范围同时
只能有一张许可/回执，busy 返回失败供上层重试，不能覆盖另一并发 route 的许可。
revision1 peer 会被拒绝，必须两端重建；旧 WebKit guest 不代表 revision2 已验。

接收 state 绑定一次 route/exchange，必须保留到接收成功或 `abort()` 清理成功。
其底层 SDK helper 复用授权输出缓冲；finish 暂时失败保留自己的 id，局部 release
暂时失败保留已知 grant。失败交换会关闭旧 route。重复调用同一 state 的 receive
只尝试 abort，不读取新 offer 或残留 delegated/mapped 包；下一次交换须使用新
route 和新 state。它不通过 query 取消其他线程或其他库的许可。

state 析构只作一次尽力 abort。若 finish 持续失败后仍销毁 state，应用只能明确
协调进程级 query 恢复，不能把它当普通并发重试；若 finish 已成而 release 仍失败，
query 已不能恢复句柄，应保留 state 重试或以进程退出收尾。

## 正常释放与退出

- 持有者清理位图、映射和句柄后调用 `release`。如果同一进程的 WebCore 引用仍活跃，
  返回 `local_views_active`。解除这些引用后可以重试。
- 生产者经 `confirm_map` 确认持有方曾成功映射。收到 `release` 回执，且本地引用
  清理完毕后，`close_after_release` 执行内核管理关闭。持有者用 `confirm_close`
  核实关闭回执。闭环之前生产者保持自己的管理句柄。
- 持有者先退出时，内核回收该进程的映射、句柄与端点。生产者确认退出并清理本地视图后，
  调用 `revoke` 关闭剩余的 grant。
- 生产者先退出时，内核回收生产者的映射和句柄。持有者原有映射与页在该持有者退出前
  继续有效。该借用封装尚未提供生产者失联后的已映射借用完成入口；内核支持局部
  grant release，但该完成路径仍由持有者退出收尾。`release` 返回
  `exchange_unconfirmed`，监督者负责处理失联的持有者。
- 委派成功而发布未确认时，`send` 保留 `published() == false` 的管理票据，供生产者
  在确认安全的时点关闭。协议中途失联且持有者可能仍在使用视图时，生产者要等待受监督
  进程退出，再调用 `revoke`。管理关闭会撤销双方所有映射，调用者负责关闭顺序。

该范围只覆盖单 grant 的 CPU 位图。原生 64 页上限与软件像素布局保持一致。大视口和
通用长期借用的传输策略仍待独立验收。

`tests/webkit_receive_recovery_host.py` 从本补丁提取实际接收/abort 方法，并调用
实际 SDK 接收 helper；IPC 与时钟为受控边界，WebCore 类型只供语法替代，测试在
映射之前结束。它验证接收状态恢复，不提供 WebCore 映射、上游构建或客体资格。

`tests/fixtures/webkit/shared_memory_transfer.cpp` 使用两个真实客体进程，对 16×8
软件位图验证两条完成路径以及双向退出顺序。验收通过 xsh 的普通应用入口启动测试驱动，
驱动按已有进程创建权调用 glibc `posix_spawn`。另通过受限的 `exec-file` 入口检查
进程创建仍被拒绝。目标回执须记录 SDK、补丁、夹具与 ELF。用普通系统镜像和上述构建
结果运行下面的命令。

```sh
python3 tests/webkit_shared_memory_transfer_guest.py --target "$TRANSFER_OUT" \
  --system "$SYSTEM_OUT" --output "$GUEST_OUT"
```

# 397edabb · Interactium MU2 窗口控制与 Alt+Tab

2026-12-27。按 [MU2 窗口契约](../contracts/mobius_multiwindow.md#resident-desktop-window-control-mu2)
和 [ABI 登记](../contracts/abi_registry.md) 在用户态实现 op25、op26 和可取消关闭通知。
核验范围是 Interactium、原生 SDK、独立控制器及窗口客户端。Qt QPA、Dock 和正式套件由集成组另验。

## 行为

- `interactium_abi.hpp` 和 `interactium_client.hpp` 增加两个独立协商位、
  `application_windows` 和 `manage_window`。普通应用请求 bit1 时服务端清除此位，
  可按需保留共享上传和关闭通知。未知位拒绝。SDK 检查长度、数量、保留位、
  窗口标志、重复对象及未用槽清零。
- `src/user/interactium/` 的 client_gate、service_loop 和 dispatcher 将私有准入票据
  传给会话。在每次查询和操作时，admission 与 IPC 传输层复查桌面和应用的实时票据、
  同一签发者、通道两端、PID 和镜像代际。sys90 的 service 查询本身排除关闭中、
  已结束和构建中的进程。桌面只能取得匹配应用的普通窗口，按对象号升序，最多八个。
- service 和 window_manager 分开记录客户端可见意图、桌面最小化和实际可见性。
  最小化保留前缓冲，取消指针捕获并抑制剩余拖动。恢复按客户端意图显示和提升。
  旧的 focus 与 close_request 保留原来的所有权检查。新关闭请求需要目标协商 bit2，
  每个对象限一条未读取通知，重复返回 -3，未支持返回 -4。普通硬件输入被逐出或清理时，
  已确认的关闭通知仍交给该对象，最终关闭由应用决定。
- 已协商 bit1 的有效桌面可用 Alt+Tab 在同一签发者的可见普通窗口间循环。
  组合键被接受后，Tab 首次按下、重复和释放一起由服务消费，Alt 的释放归原窗口。
  无可切换窗口或桌面未获权限时保留原来的按键路由。

## 验收与复跑

在 `aeec8e84` 的独立快照叠加本组代码与夹具。macOS arm64，Apple Clang 21.0.0，
Python 3.12.15，x86_64-elf GCC 16.2.0，QEMU 11.1.2 TCG，BIOS，单核，512 MiB。

```sh
export XOS_QMP_TRANSPORT=pipe
python3 -B scripts/build.py --quiet-demos-on-launch
python3 -B tests/interactium_admission_host.py --output build/mu2_host
python3 -B tests/interactium_shell_windows_guest.py --system build --output build/native
python3 -B scripts/build_mobius_multiwindow_probe.py --sdk build/sdk --output build/legacy_fixture
python3 -B tests/mobius_multiwindow_guest.py --system build --fixture build/legacy_fixture --output build/legacy_guest
```

1. 宿主 8 套测试各运行普通版和 ASan/UBSan 版，16 次通过，另有 7 个严格语法配置通过。
   新增 `tests/interactium_shell_windows_test.cpp` 覆盖不同签发者、应用伪报桌面角色、
   过期对象与代际、旧票据撤销后重新授权、异常消息长度、短回复、客户端隐藏、捕获、
   前缓冲、队列压力、重复关闭、Alt+Tab 重复与回绕、无目标和资源回收。
2. 新增 `tests/fixtures/interactium_shell_windows.cpp` 与原生客体脚本。
   从匹配的 SDK 链接无 libc 的 ELF，启动器通过私有控制通道准入两个子进程。
   一个应用持有两扇独立窗口，桌面用 op25 发现对象。PS/2 Alt+Tab 切换后，
   Alt 释放仍交给第二扇，X 落到第一扇。最小化第一扇后 Y 落到第二扇，恢复后 Z 落到第一扇。
   第一次关闭由应用取消，第二次由应用自行销毁，旧对象上的激活请求被拒绝。
   扫描输出采样依次为 `228844 / 3344cc`、`101820 / 3344cc`、`228844 / 3344cc`。
   注销时授权、连接、会话、窗口、可绘制表面和队列占用均归零。
3. 原有双客户端多窗口客体 19 项回归覆盖上传与回收、交叠绘制、输入、异常及服务重启。
   初轮在构建后更新宿主测试清单，原生脚本先报告输入不一致。还原原清单后通过。
   最终将宿主和客体夹具与服务端一起冻结后完整复跑。下次接口或服务有变更时按上列命令重建复验。

最终构建 `939e9fa3cc5e7d67`。原生启动器 PID 12，应用 PID 13，桌面 PID 14。空闲页、任务和完成槽
在会话退出后回到图形服务基线 123190 / 4 / 2，停止服务后回到 129439 / 2 / 0。

| 工件或本地回执 | SHA-256 |
| --- | --- |
| 系统 ISO | `5a075324ea43965269bd09627096373fb743f462cef663ed6bef3f5a26eb58b3` |
| 系统 manifest | `9ce0054ba736d56c60e976af437f8a61d516505ba3f444fee6511a0640676ead` |
| 原生 SDK 目录 | `f4aa961891254834c769600284bb13320ec945f17524288f1b7d1decc7ec91d9` |
| MU2 ELF | `6d06248fa4c107dfcf531c4c98dab96dc986c3de638543f91c11177280ed4347` |
| native/mu2_serial.log | `fee88ecb702abd0691ebc3efa105061bc03bcc56b5f625e6ef975f44a9b49178` |
| native/ready.ppm | `334be677d133eb3f4458dc8aebe716d02f0cf2a0e501d8b6b4814ad3cd1733ec` |
| native/minimized.ppm | `7f596a3005f4104d4d28d29759309b8767a7d9efede2cc3a646e2fc7c6565d05` |
| native/restored.ppm | `72a356946229e5afc755c13945983f3cf93e1101f4cba41a6174c0b9b650d954` |
| mu2_host/report.json | `d5c623c5c8b4f6350520e81e56921f0cfd561d7b82253e1aaba6dada4d1811ba` |
| native/report.json | `198709dfb204231564324b78f456d3bd85c4e1dce16636361775fba48b432378` |
| legacy_guest/report.json | `b2a3fe4c99bdc620bbdb26d89f2cff5db6c912cb3517367c8cf3b5d42ae7b6f4` |

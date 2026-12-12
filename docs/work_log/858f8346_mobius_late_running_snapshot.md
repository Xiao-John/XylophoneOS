# 858f8346 Mobius late running snapshot

2026-12-12，Mobius 复核负责者认领 #642 基线 `36a8ae77` 中
`src/ports/aurora_desktop/session_client.hpp` 与
`tests/mobius_session_client_test.cpp` 的过期快照处理与宿主回归。
验证范围包括旧版复现、修复后普通构建和 ASan/UBSan。

## 原因和修复

桌面线程在 `list_running` 回复排队后暂停到 5 秒期限，首次 `poll` 先报告超时并
清空请求。下一次轮询读到同一代控制器的旧 `running_snapshot`，原逻辑只识别
已过期的启动和查询结果，错误地关闭了连接。现在三种回复共用原有的过期条件，
包括请求号大于握手号、小于当前请求号（空闲时小于下一请求号）、接收时已到期限。
过期帧被读走，新请求继续等待自己的回复。未过期的重复快照仍会导致断开。

## 复现与验证

宿主使用 Apple clang 21.0.0（clang-2100.4.1.1）、Python 3.12.15。
先只加入 `late_snapshot()` 测试，在旧客户端上执行

```sh
c++ -std=c++20 -Wall -Wextra -Werror -Wconversion -Wshadow -I src/shared/include -I src/user/include tests/mobius_session_client_test.cpp -o before
./before
```

退出码 1，报 `FAIL expired snapshot is drained without completing the fresh request`。
修复后执行 `python3 tests/mobius_session_host.py --output build/mobius_late_snapshot`。
普通与 ASan/UBSan 两种构建各通过 model 202 项、client 59 项。
测试模拟单调时钟与通道，包含迟到快照、后续新请求成功和未超时的重复快照断开。

SHA-256

- `session_client.hpp` — `ddec06384953e0a6f115d689a03d77c66c5da653cbaee0e3d16aa15d4fd7b392`
- `mobius_session_client_test.cpp` — `3d5ecd0e1b09525419c45e4880eceb351d909f4bde3640a46e9bd8631d091e2a`
- 本次临时产物 `build/mobius_late_snapshot/report.json` — `017a0678821a7cc3c6b3adac629222d5f0298666a0f25bb058f38a0b12ddef83`

本次未运行 LeakSanitizer、真实内核 IPC、Qt 和客体。下一步用整合后的桌面重新构建
产品镜像，复验繁忙时跨过轮询期限后的连接及后续应用列表刷新，继续 Qt 20 轮验证。

<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XEW resident Xsh console attachment

2026-12-27，`codex/xew_apple_silicon`，起点 `c20525e7`。
[操作说明](../../tools/xew_macos/README.md#接入常驻-xsh) ·
[接口契约](../contracts/apple_virtualization.md#15-常驻控制台) ·
[实机回执](../reports/xew_console/README.md)

## 同一台 VM 中的命令和交互

`xew start` 之后可以用 `xew attach` 或 TTY 中的裸 `xew` 进入同一个 Xsh。
按 Ctrl-] 后 CLI 返回 0，再次接入能看到仍在编辑的行。宿主的
`resident_session.swift`、`resident_console.swift` 和 `attached_terminal.swift`
分别负责独占接入、保持 VZ 串口和恢复 termios。本机控制连接先查 uid 与 generation，
收到成功握手后转发字节。主队列使用非阻塞 socket 和串口管道，输出积压和离线重放均有上限。
独占 `xew run` 的 Ctrl-] 仍是强停。

Apple 命令启动在 `src/kernel/runtime/tasks.cpp` 创建 Files、xew_agent、
supervisor 和 console。supervisor 拥有 Files 启动会话，agent 使用普通会话，
启动的子进程也继续使用普通会话。两条私有 sys81 通道只在 agent 与 supervisor 之间
传送就绪、唤醒和交还信号。XEW1 增加请求 7 和结果 8，沿用原有帧与内核 ABI。
`scripts/aarch64_users.py` 和 `scripts/build_aarch64.py` 让实际编译和依赖扫描
使用同一组 Apple 条件。Xsh 在首次唤醒之前睡眠，普通命令不会先运行交互程序。

`src/user/services/xew_console.hpp` 以当前请求号和单调期限处理交还。
子进程尚在运行或有完成记录时拒绝交还，迟到请求失效。
`xew_agent.cpp` 在首次接入时检查恢复标记，收到 busy 后继续服务。
需要独占的维护操作使用停机后的 `xew run`。宿主先查能力再发新操作，
可用原版本和原工作盘回退。断开只保留本代内存，保存文件并同步停机后才能跨启动读回。

## 实测时发现并修正的问题

- 第一次手动重连到编辑器时，草稿还在但提示符没有刷新。现在
  `supervisor.cpp` 和 `file_ui.cpp` 都能在接入时重绘，编辑器只重绘回显过的完整字符。
  实测包括输入到一半的中文行和 `:r` 替换行。
- Darwin PTY 的会话首进程可能等待 master 读取最后一行才退出。三次先等待都在排空后
  返回 125，另八次边读边等均正常。测试封装改为边读边等，在 PTY 撤销前由作业控制进程
  比较原 termios。普通 Xsh 的 wait 断言使用实际的 `program cancelled (code=-9)`。
- 第一轮 Apple 32 组与独立包 7 组通过后，QEMU virt 构建 `394e408f14e612e7`
  在 fault_nx 停止。[原始串口](../reports/xew_console/virt_interleaved_serial.log)
  显示 PID 21 的子进程输出插在 loader 的前缀和 PID 之间，wait 仍返回预期的
  vector 14 与地址。Xsh 改为在一次短写请求里给出完整启动行。超长路径至少把前缀
  和 PID 一起写出，再接续原路径。保留原测试对完整标记、PID、异常地址和资源回收的要求。
  [重建后串口](../reports/xew_console/virt_checked_serial.log)记录同一例与后续用例。

## 构建与验收

```sh
lab=build/xew_lab
python3 scripts/build_aarch64.py --build-dir "$lab/virt" --trusted-virtio
python3 scripts/build_aarch64.py --build-dir "$lab/virt_maintenance"
python3 tests/aarch64_native_smoke.py --system "$lab/virt" --denied "$lab/virt_maintenance" --output "$lab/virt_checked"
python3 tests/aarch64_boot_smoke.py --build-dir "$lab/virt"
python3 tests/aarch64_boot_smoke.py --build-dir "$lab/virt_maintenance"
python3 tests/aarch64_sdk_host.py --system "$lab/virt"
make smoke_xew
python3 scripts/license_audit.py --repository-only
python3 tests/report_manifest_check.py
python3 tests/check_public_evidence_paths.py --index --base b2b578c5
git diff --cached --check
```

Apple Silicon，macOS 27.3（26C62），Swift 6.4.4，macOS SDK 27.3，Python 3.12.15。
QEMU 11.1.2 的独立 virt 构建为 `60b6131cb3be2cd7` 与 `3c609145f2b44305`。
两种介质配置各三个固件用例通过。SDK 六项与原生五次启动、十四项检查通过。

实机配对构建 `212a23db2c62e7be`。本地签名的 ZIP 有 102 个成员、995,153 字节，
SHA-256 为 `e2e8a118d104332e5ffc6c2155b31a936989a8b3ae77168f6f70dbc5aad4305c`。
Swift 链接有两条本机 CommandLineTools 搜索目录警告。交付范围为当前 Apple Silicon
主机上的本地 ad hoc 包。其他 macOS 版本、Developer ID 签名、公证、PC 安装未运行。

`tests/xew_host.py` 四组宿主夹具、Apple SDK 六项、`xew_macos_smoke.py`
32 组与 `xew_package_smoke.py` 七组全部通过。九次 PTY 接入包含 Ctrl-]、
外部 SIGTERM 和服务强停。草稿经交还、导出、同步停机和冷启动逐字节比对，
回收前后均为 121131 个空闲页、4 个任务、0 个完成结果。
独立的一代命令服务启动并回收 PID 5 至 78 的 74 个子进程。
五次 hello 的中位耗时为冷启动 840.41 ms、已常驻 197.85 ms，计时口径同
[原常驻验收](../reports/xew_resident/README.md)，仅为这次本机样本。

另用上一版独立包在新实例写入 `upgrade.txt`。设置 `XEW_SYSTEM` 为旧客体后，
新宿主拒绝 attach，旧客体继续执行 hello 并同步停机。恢复当前系统目录后，
对同一实例启动 `start`，在 `attach` 中读回文件。每十秒核对一次状态，共六次，
然后在 Xsh 执行 `exec demo continued`，断开后从 macOS 执行 hello 和 stop。
冷启动导出后核对文件与三个实例文件的 inode。该单独复核的命令和回执见
[升级复核](../reports/xew_console/README.md#可移包与实例延续)。

额外在新的 512 MiB 测试盘导入本轮 SDK 产出的 `demand.elf`，
通过 `tests/aarch64_native_smoke.py` 的 session 与 prepare 进入 Xsh，
连续 48 次调用 `tests/f22_demand_zero_guest.py` 的 fault_nx 用例。
每次另查完整启动行、fault 和 reclaimed 同 PID。PID 10 至 57 全部通过，
每次均回到相同的页、任务和完成计数。[原始串口](../reports/xew_console/virt_repeat_serial.log)

下一步可用同一宿主通道对接有限的标准输入。当前 exec 的 stdin 为 EOF，
常驻终端只允许单个交互客户端，网络、图形与跨主机发行尚待验证。

仓库许可审计通过 2682 个受跟踪源码。公开路径增量为 PUBLIC_READY，
两处 DOUBTFUL 均是控制服务与测试按 uid 生成的临时 socket 目录。
五个 XEW 报告和 AArch64 抢占报告清单通过。全仓清单仍有 19 个旧格式错误，
报错数组与上轮一致，逐个核对清单字节与 `b2b578c5` 相同。

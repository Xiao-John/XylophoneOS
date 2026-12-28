<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XEW 常驻 Xsh 终端实测

2026-12-27，Apple Silicon，macOS 27.3（26C62），Swift 6.4.4，
Apple Virtualization.framework，1 个虚拟 CPU、512 MiB 内存。
客体构建为 `212a23db2c62e7be`。[实机回执](report.json)记录 32 组检查，
[独立包回执](package.json)记录用同一宿主、客体和 SDK 通过的 7 组检查。

## 在终端中试用

从源码运行 `make smoke_xew` 可复建并执行两组验收。以下命令使用新实例。

```sh
tmp=$(mktemp -d)
export XEW_INSTANCE="$tmp/instance"
build/xew start
build/xew attach
```

在 `xsh>` 输入 `ps`，然后输入 `exec demo` 但先不回车。按 Ctrl-] 返回 macOS，
执行 `build/xew exec hello`。再直接运行 `build/xew`，看到先前的输入后接着输入
` continued` 并回车。demo 返回 42。按 Ctrl-] 后执行 `build/xew stop`
和 `build/xew last-exit`，应看到 `reason=agent_stop sync=confirmed`。

## 观察

| 操作 | 客体与宿主结果 |
|---|---|
| [首次接入](attach_first_serial.log) | 四个服务，拒绝 kill 2，demo 返回 42。接入期间第二个终端、暂停、执行和正常停机均报告 busy |
| [半行和历史](attach_line_serial.log) | 中途交还一次给宿主执行 hello，裸 xew 接回 `cat /xew/re`，补完后读回原文件，上箭头可再执行 |
| [编辑器输入](attach_edit_serial.log)和[替换行](attach_replace_serial.log) | 普通行与 `:r` 中断再接入均重绘。草稿未保存时拒绝导入、导出、执行和正常停机。保存 36 字节后导出与冷启动导出的字节相同 |
| [前台 spin](attach_foreground_serial.log)与[重新接入](attach_cancel_serial.log) | 前台运行时尝试正常停机返回 busy，重连后 Escape 取消得到 -27，随后启动后台 spin |
| [终止后台任务](attach_kill_serial.log)和[回收](attach_wait_serial.log) | 活动和已退出待回收时都拒绝停机。wait 得到 -9，恢复到 121131 个空闲页、4 个任务、0 条完成记录。同步停机成功 |
| [强制停止](attach_force_serial.log) | 新一代实例强停记录为 143 和 sync=unconfirmed，终端返回 125，之后可重新启动运行 hello |

九次接入均在真实控制 PTY 上运行，作业控制进程在终端退出后逐项比较 termios。
其中一次 SIGTERM 只结束终端并返回 143。旧 generation、暂停中的 VM、存在恢复标记
的实例均拒绝接入。完整测例见[终端检查](../../../tests/xew_console_checks.py)。

## 可移包与实例延续

本地 ad hoc 签名的 ZIP 有 102 个文件，压缩后 995,153 字节。第一次启动时还原
512 MiB 盘，实占 2 MiB。在仓库外从包内 SDK 编译普通 ELF，用常驻命令写入文件，
[接入终端](relocated_attach_serial.log)读回后再执行 hello。移动包后，独占
[Xsh](relocated_serial.log) 仍可读回文件。[宿主记录](relocated_host.log)
中这次独占启动以 SIGTERM 结束。

[升级复核](continuity.json)用上一份独立包创建工作盘并写入 `upgrade.txt`。
新宿主与旧客体配对时，attach 返回 unsupported_profile，原 VM 仍可运行 hello 并同步
停止。新宿主和新客体使用同一实例，[终端](long_attach_serial.log)读到原文件。
每隔约十秒检查一次状态，六次均保持相同 generation 和 `activity=console`。
约一分钟后执行 demo 得到 42，离开终端后运行 hello，再同步停机、冷启动导出。
文件字节与原输入相同，工作盘、机器标识和 EFI 变量文件的 inode 保持一致。

[独立 QEMU virt 回归](virt.json)使用两套单独构建，覆盖六个固件用例、五次原生启动和
十四项原生检查。Apple 与 virt 的 SDK 各通过六项宿主检查。
[首轮串口](virt_interleaved_serial.log)可见子进程在 Xsh 打印 PID 之前抢先输出，
导致 fault_nx 的检查无法提取 PID。Xsh 合并启动行后，用原测试
[再次运行](virt_checked_serial.log)，三项故障测试均按进程身份和异常地址通过。
随后在单独的工作盘上[连续运行 48 次 fault_nx](virt_repeat_serial.log)。PID 10 至 57
均可逐一核对完整启动行、异常和回收，前后资源计数相同。

所有串口与宿主日志保留原始字节。JSON 为回执摘录，核对日志摘要后以平铺根清单记录。
Apple 和独立包完整回执由 `make smoke_xew` 写到 `build/xew_guest/checks_*/`
和 `build/xew_guest/package_checks_*/`。升级复核使用[上一版包](../xew_package/README.md)
单独执行，未计入上述两组数量。

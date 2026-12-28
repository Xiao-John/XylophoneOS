# 18682eff MWH Linux glibc posix_spawn 及文件动作

2026-12-28。接续[Linux execve](0395c896_mwh_linux_execve.md)。使用
[受控进程页视图](95e9d096_mwh_controlled_process_views.md)，具体边界见
[Linux 进程契约](../contracts/mwh_linux_processes.md#posix_spawn)。

## 实现

锁定的 Ubuntu glibc 2.35 使用单独的 MAP_STACK 和临时信号掩码。在 XOS 的
跟踪中可见 clone3 (435) 返回 ENOSYS，随后回退到 clone (56)。
[代理入口](../../src/user/mwh/linux_spawn.hpp)单独处理精确的
CLONE_VM | CLONE_VFORK | SIGCHLD，要求根进程只有主线程、无其他子进程且
不在信号处理函数中。其余创建路径沿用 fork 和线程契约。

[broker](../../src/user/mwh/broker.cpp)按 fork 的可继承范围复制文件描述符，
[线程模块](../../src/user/mwh/linux_threads.cpp)给助手独立的信号动作和掩码。
内核授予独立页表和共享现驻页。子事件被处理之前，父线程用 op28 停在原
系统调用。新映像提交成功或子绑定退休且本地资源释放之后，代理才以 op25
取得父等待事件，恢复时返回真实的正 Linux 子 PID。运行库的助手把启动错误
写入共享内存，父运行库自行读取并回收该子进程。代理只需要处理通常的文件、
信号、换图、等待、退出等操作。

## 实测

[Linux 夹具](../../tests/fixtures/mwh/process_spawn.h)与原有
[进程程序](../../tests/fixtures/mwh/process_probe.c)一起编译，使用锁定的头文件、
CRT、动态加载器和 libc。XOS 与 Ubuntu 5.15.0-25-generic 分别在单、四核 TCG
客体内执行同一份 x86-64 ELF。Ubuntu 开机实核 ELF、true、动态加载器、libc
及四份错误输入的散列。XOS 在三套系统上使用同一个新代理和工作盘，每次
引导前另计盘摘要。页数、任务和完成记录在各条命令后对照该次启动基线。

| 模式 | 观察 | 系统 |
| --- | --- | --- |
| spawn | 先启动 true，再启动自身并退出 127，区分启动成功后的 127 和启动失败 | v11、Ubuntu |
| spawn_actions | 文件动作清除同号 FD_CLOEXEC、复制管道、关闭原槽及打开只读 libc。子读取 eventfd 的 19 和 ELF 标记，传回四字节。核对独立的父文件表、信号动作和原有 SIGCHLD、SIGTERM 屏蔽，子使用 SIGUSR1 屏蔽及 SIGUSR2 默认动作，退出 37 | v11、Ubuntu |
| spawn_errors | 缺文件、损坏程序、损坏解释器、无效 dup2 源、只读打开缺文件，分别返回 ENOENT、ENOEXEC、ELIBBAD、EBADF、ENOENT。每次子 PID 输出保持原值，wait4 得到 ECHILD，最后启动 true 成功 | v11、Ubuntu |
| spawn_view | 单独用 glibc clone，在助手退出前写入共享全局和父栈。父返回时立即看到 71 和 219，收回退出码 37 | v11、Ubuntu |
| spawn_scope | 空栈、未对齐和缺失映射分别拒绝。有效子进程的首次调用 mmap，以及随后 mprotect、munmap 和嵌套 fork 均返回 EOPNOTSUPP，子仍能写回并退出 37 | v11 |
| spawn_busy | 同伴线程正在管道读取时 clone 返回 −95，posix_spawn 返回 1，errno 为 EOPNOTSUPP。唤醒同伴、join 和关闭成功 | v11 |
| spawn_old | 新代理在 v9 和 v10 的 clone 返回 −38，posix_spawn 返回 1，errno 为 ENOSYS，父保持原 PID 输出、无未领取子进程 | v9、v10 |

| vCPU | XOS v11 | XOS v10 | XOS v9 | Ubuntu |
| --- | --- | --- | --- | --- |
| 1 | 30/30 [129432, 2, 0] | 5/5 [129435, 2, 0] | 5/5 [129436, 2, 0] | 18/18 |
| 4 | 30/30 [129431, 2, 0] | 5/5 [129434, 2, 0] | 5/5 [129435, 2, 0] | 18/18 |

各档离线重放在副本中删改或重复事件，拒绝计数如下。

| vCPU | v11 | v10 | v9 | Ubuntu | 原生 |
| --- | --- | --- | --- | --- | --- |
| 1 | 140 | 10 | 5 | 48 | 64 |
| 4 | 140 | 10 | 5 | 48 | 64 |

两档各记录 11 次真实助手创建，其中 4 次在换图后释放父进程、7 次在助手
退出后释放。每次都核验开始、恢复前的唯一期限等待捕获及释放原因、
恢复与一次性 wait4。v10 还执行 exec_shared，v9 检查 exec_old，二者保留
true 与 glibc fork 的回归。逐项记录和原始串口见[报告](../reports/mwh_linux_spawn_1228/README.md)。

## 复跑与边界

`OUT` 和系统构建见[原生记录](95e9d096_mwh_controlled_process_views.md)。
`RUNTIME`、`HEADERS` 是[动态输入](../../scripts/prepare_mwh_inputs.py)和
[线程输入](../../scripts/prepare_mwh_thread_inputs.py)通过 `--output` 准备的目录。
`BOOT` 由[Ubuntu 对照输入](3cd23d43_mwh_process_linux_control.md)准备。
本轮复用已有输入并逐项复核。

```sh
set -eu
cd "$OUT/xos"
export XOS_QMP_TRANSPORT=pipe
for test in tests/mwh_context_frames_host.py tests/mwh_linux_*_host.py tests/mwh_page_update_host.py; do
  python3 -B "$test"
  python3 -B "$test" --sanitize
done
for test in tests/mwh_inputs_test.py tests/mwh_linux_roles_test.py tests/mwh_linux_trace_test.py; do
  python3 -B "$test"
done
for n in 1 4; do
  python3 -B tests/mwh_linux_process_guest.py --system build --inputs "$RUNTIME" \
    --thread-inputs "$HEADERS" --compat-system "$OUT/compatibility/build" \
    --compat-images-system "$OUT/compat_images/build" --cpus "$n" --output "$OUT/guest$n"
  python3 -B tests/mwh_process_linux_control.py --guest "$OUT/guest$n" \
    --inputs "$RUNTIME" --kernel "$BOOT/vmlinuz" --busybox "$BOOT/busybox" \
    --output "$OUT/linux$n"
done
```

普通和 ASan/UBSan 两轮均完成 12 组宿主检查，进程组八项。输入、角色、跟踪
三个 Python 单元组共六例。先导测试发现子进程在首次系统调用即被拒绝时，
原生 TID 还未绑定，代理无法送回错误码。现先核验身份并登记子线程，再在
动作执行前检查允许的调用。首次 mmap 和随后的拒绝路径均纳入客体回归。

另一轮先导把创建失败的系统调用错误码直接当成库返回值，导致夹具在观察到
−95 后中止。核对锁定 libc 的 x86-64 指令，0x125a1e 处的 `__clone` 把正错误码
写入 TLS 并返回 −1，0x1131a0 处的启动路径对 −1 取负。夹具现在分别检查
库返回 1、底层 errno、输出 PID 未变和无待回收的子进程。

本轮限单线程根进程、单个启动助手及换图前的受限调用。后续共同映射、进程组、
多线程 posix_spawn 和完整 SIGCHLD 处理仍需独立实现与验收。先关闭助手入口、
退出活动实例，再成套替换 launcher 和 broker。原生部分按页视图契约回滚。

| 输入或产物 | SHA-256 |
| --- | --- |
| Linux process_probe.elf | `caef91bc28e0120b0b4c5ab4f9a0b8d9530c566b91658f2cee28feae3b242446` |
| XOS mwh.elf | `973a2f79e73f53165d77410d44fd6ccc277a83a92b5094adbbab64aaa71b0a00` |
| Ubuntu libc | `4ebb1967c395ca547dcfeaeeab7a2819724604a331aede44e8a749a7e1a4628e` |
| Ubuntu 内核 | `f429529f3a54a26a737f8ff8d4087702e88218fe906da91fdc80c76a225ae31b` |

| vCPU | 原始文件 | SHA-256 |
| --- | --- | --- |
| 1 | XOS 进程及兼容报告 | `461bc4d0ca483c86a2748d219c4b455b2275df91ddfbbf8e8eb0b8d4317aaac8` |
| 1 | XOS v11 串口 | `9b1655da3c1ba250d15d8f2a18652731b64189bbd3fc3df788bfb73cd2edc031` |
| 1 | XOS v10 串口 | `83477807e51bb55f30ef3ed9b718d3779705d862e3c60c4f1a838ea088f9829b` |
| 1 | XOS v9 串口 | `1115ca7e64085f5641050ba90d61ef59b8515e001f299d68d370396f5a1cad37` |
| 1 | Ubuntu 报告 | `4ebf0d4b41cb322960ce3436a1e555544bc653a8bca76c9064b63ac5e8e48a9e` |
| 1 | Ubuntu 串口 | `359946bc14f2db9ecfb51d116773856e8c71f914d12c1a4e38c59c73a61b088a` |
| 1 | 原生执行域报告 | `5299cfeb2e285ff5f399af24dc4320dc36eedc762f7677638d27635cd7b6dd2e` |
| 1 | 原生执行域串口 | `ac0b6c45b611db5242aa7ceb78b8f6a8111eb098ca4ba04c6df9f4978f072bb3` |
| 4 | XOS 进程及兼容报告 | `3e8f78c27c2192eb2d0b180e1dd13da90c83292c183b54197e0c8913777adefd` |
| 4 | XOS v11 串口 | `59baa49443d1e284708ae8342dec96c46ead83bf4d09fb75f5bfd3b51bcd58d1` |
| 4 | XOS v10 串口 | `2df1291368c9ea3f3b7c5d7db64a2a9b65731184833aaa9eab80616ea48e0440` |
| 4 | XOS v9 串口 | `eaacb7bf7fbfa45718551d15dd27885c01ef65ee0f8fc1f2a6b437647fb6ee5c` |
| 4 | Ubuntu 报告 | `a8ebd61f28249959619b8d68f6537f606a49d7003527d949b5830ea4f2c94e52` |
| 4 | Ubuntu 串口 | `6b6198a5d1b42f95289f94ce699c18a7dd22cfec9f2e89073a539a9637884406` |
| 4 | 原生执行域报告 | `193fc3174905bdfae51ff3687174738148200c68a46a1f910b1251a3fd217484` |
| 4 | 原生执行域串口 | `cccb4a951ac00c3a6cd53c56b00e96d145edd3397ed1001b75015590d760e86f` |
| 4 | 页面更新严格复跑报告 | `c627650d19a4b43e3d2605da17c3cd291b08958cf49c3ebc675e1a1aded17e5e` |
| 4 | 页面更新严格复跑串口 | `0c62dc588a815834e086817f8e1ba4d10960796d0e165a1c457e4081a50b1ee5` |

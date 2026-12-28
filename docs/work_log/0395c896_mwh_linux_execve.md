# 0395c896 MWH Linux 主线程 execve 与旧内核回退

2026-12-28。接续[fork 与 wait4](95a3c54b_mwh_linux_processes.md)和
[套接字继承](77391719_mwh_fork_unix_sockets.md)。使用
[原生受控换图](5a840b32_mwh_controlled_images.md)完成独立进程换图，契约见
[Linux 进程](../contracts/mwh_linux_processes.md#execve)与
[描述符](../contracts/mwh_linux_descriptors.md)。

## 实现

- [broker](../../src/user/mwh/broker.cpp)只在 op38 完整查询成功且调用者是
  唯一存活的主线程时处理系统调用 59。正在执行信号处理函数时返回 EOPNOTSUPP。
  [参数捕获](../../src/user/mwh/linux_exec.hpp)按页边界复制参数和环境，每个
  向量最多 24 项，每项含终止符最多 4,096 字节，路径与全部字符串合计最多
  16,384 字节。限制在实例私有根内的绝对路径。
- [私有通道](../../src/user/mwh/runtime.hpp)传计数和字符串。
  [launcher](../../src/user/mwh/launcher.cpp)复查边界，沿用首次启动的 ELF 解析、
  解释器、映射权限与栈布局，重新生成随机数据。AT_EXECFN 使用执行路径，
  可与 argv[0] 相异。代理预留映射账本后再提交，失败时撤销已知未提交的阶段。
- 成功后核对首次新陷入的身份和代次，释放旧映射引用，
  [按当前进程关闭 CLOEXEC](../../src/user/mwh/linux_descriptors.hpp)，
  [重置信号现场](../../src/user/mwh/linux_threads.cpp)，保留屏蔽字、待处理信号
  和显式忽略动作。其他进程的文件表、亲子关系及等待结果继续可用。

## 实测

[进程程序](../../tests/fixtures/mwh/process_probe.c)的[换图夹具](../../tests/fixtures/mwh/process_exec.h)
由锁定的 Linux 头、CRT 和 glibc 构建。两档 XOS 和 Ubuntu 执行同一份 x86-64
动态 ELF。Ubuntu 5.15.0-25-generic 在 384 MiB TCG 客体内重新计算探针、解释器、
libc、true 及四份错误输入的摘要，并逐项记录退出值。XOS 每条命令后检查页、任务
和完成记录恢复。详见[无损串口与重放](../reports/mwh_linux_execve_1228/README.md)和
[逐项结果](../reports/mwh_linux_execve_1228/results.json)。

| 模式 | 观察结果 | 对照 |
| --- | --- | --- |
| exec_child | glibc fork 后子进程换图，保留父子身份与打开文件偏移。三个 4,095 字节字符串、空串和字面量传递正确。旧信号动作及备用栈重置，忽略、屏蔽与两种待处理信号保留。子进程退出 37 | XOS、Ubuntu |
| exec_chain | 父进程连换两次，首次关闭最后写端让子进程读到 EOF，继续由第二条管道协调。收回原有子进程后再 fork 并执行 true。XOS 的 PID 顺序为 1、1、3，代次为 2、3、2 | XOS、Ubuntu |
| exec_errors | 缺少文件、损坏程序、缺少或损坏解释器、空路径和四个坏指针共九次失败。原 PID、文件、全局变量、TLS 与信号现场完好，随后执行 true 成功 | XOS、Ubuntu |
| exec_shared | 保留 memfd 数据、epoll 与 eventfd，CLOEXEC 槽及最后引用消失的订阅被移除，旧共享视图释放后可截短 memfd | XOS、Ubuntu |
| exec_limits | 八次参数、路径与容量拒绝后，以空参数、空环境向量成功换图 | XOS v10 |
| exec_busy | 同伴线程阻塞时返回 -95，唤醒同伴并 join 后同一程序重试成功 | XOS v10 |
| exec_old | v9 同一新代理的 fork 仍可用，execve 返回 -38，子进程的 PID、FD_CLOEXEC 保留，父进程收回退出值 37 | XOS v9 |

| vCPU | XOS v10 | v10 资源 | XOS v9 | v9 资源 | Ubuntu |
| --- | --- | --- | --- | --- | --- |
| 1 | 24/24 | [129435, 2, 0] | 4/4 | [129436, 2, 0] | 14/14 |
| 4 | 24/24 | [129434, 2, 0] | 4/4 | [129435, 2, 0] | 14/14 |

每档 v10 六个新增场景共 8 次换图及 18 次预期拒绝，全部成功换图均在新陷入处
观察到相同代次。v9 在同一工作盘上依次运行 true、glibc、exec_old 和 true。
两次启动间工作盘经过写入，[输入](../reports/mwh_linux_execve_1228/inputs.json)分别
保留启动前的整盘摘要。Ubuntu 另跑既有十项共同模式。每档又对 v10 新增场景的
PID、代次、恢复及成功标记逐行删除或重复，62 份副本均被拒绝。v9 删除或重复通过
标记并改变返回值，三份均被拒绝。Ubuntu 四个换图模式分别删除或重复起点、通过、
结束事件，24 份均被拒绝。

## 构建与复跑

系统、宿主工具和两套源码树的复建步骤见[原生记录](5a840b32_mwh_controlled_images.md)。
`OUT` 沿用该次独立目录。`RUNTIME`、`HEADERS` 分别是
[动态输入](../../scripts/prepare_mwh_inputs.py)与
[线程输入](../../scripts/prepare_mwh_thread_inputs.py)通过 `--output` 准备的目录。
`BOOT` 由[Ubuntu 对照输入](3cd23d43_mwh_process_linux_control.md)准备。
本轮复用已有输入，逐份重核摘要。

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
    --cpus "$n" --output "$OUT/guest$n"
  python3 -B tests/mwh_process_linux_control.py --guest "$OUT/guest$n" \
    --inputs "$RUNTIME" --kernel "$BOOT/vmlinuz" --busybox "$BOOT/busybox" \
    --output "$OUT/linux$n"
done
```

12 组宿主程序分别在普通与 ASan/UBSan 模式通过，其中进程组七项覆盖字符串捕获、
计数边界、CLOEXEC、别名、继承与回退。输入、角色和跟踪三组 Python 单元测试
共六例通过。先期试验中，一次夹具输入变化被拒绝，一次连续换图超过宿主单命令
90 秒等待，另一次试验手动中断。最终使用冻结源码，六个换图模式的宿主
等待上限为 240 秒，内核每次请求仍为 30 秒。

| 输入或产物 | SHA-256 |
| --- | --- |
| v9 源码 | `cb82d125ababd8df34941e156ad789dd51f26dfcc43495060c3495cee5810303` |
| v9 系统清单 | `31801eb6a337b3950a4ad499f9fe8bc6ec5706fac48c61433a38ac06a8b44b0b` |
| v9 SDK 清单 | `9bf6a173677ece11c63accfc02ceb7900504a192f5834a29320b7ec4e82295a0` |
| v9 ISO | `d5a64f145945f4349183598c30fbae9fd18dc520c2610bac54d603ff5bd1a064` |
| MWH 原生 ELF | `7099c426109a9fb346efeaef245ae9197951b0ab59b2c2899ff69b0aa2dc0820` |
| Linux 进程 ELF | `265c54cb68072b63ec071e002aa96ffb516697ce9f0fc9e466417ad0df0491fb` |

| vCPU | 原始文件 | SHA-256 |
| --- | --- | --- |
| 1 | XOS 进程及兼容报告 | `b9a827fde5af7e8099f4d53a104118a5c0996668095dc5caf8e26263aa682021` |
| 1 | XOS v10 串口 | `f73db875f3c377add96de0eb6d8bd6d676feead4e6fa7f8b7751b64e41ea9c26` |
| 1 | XOS v9 串口 | `3474b037f145687152341bda95bfeff48795f6d912561bf3fc5c28757add7640` |
| 1 | Ubuntu 报告 | `95627249a3e6136b15bf8ea0454988f5d719aa9d710e64780301195ffcfc3f2a` |
| 1 | Ubuntu 串口 | `cfb2359fea5496010c46b896fc64e60eb3c37b9a29c4ddf00d04d3966e0b9f8a` |
| 1 | 原生执行域报告 | `5a5bb4568fb9f622b72db3b4edba754e8d130cf88245f11c1c42bfb7c2f391b6` |
| 1 | 原生执行域串口 | `ecc998dc09ae7ce8f211cc8ac959401c2ac0daa4a2cbd155b1ff48dfa4dba4ff` |
| 4 | XOS 进程及兼容报告 | `734f0885660d486bd7a8db2f5d586e37faf168451d02402877c0a76ec468bf55` |
| 4 | XOS v10 串口 | `1a69096ac1fcab5f97d72e7d9f28c3668904631c3818f51326dab6315b045f90` |
| 4 | XOS v9 串口 | `f3d0a2b1916376a6234df32109d47d503155a5a1a8c22c556146f5821c5761bd` |
| 4 | Ubuntu 报告 | `91cd2571ff77107d6600e6d050b57e9c10d8c9a30bbf6206dea6b42b8feb135a` |
| 4 | Ubuntu 串口 | `62037b6244a4d3a31f63d403e543674757fa1834a7af967354f60f3f88ed5836` |
| 4 | 原生执行域报告 | `1b47d0267ae04502f90195536eaaf0475088176280a20caa236f2cf1dfae2944` |
| 4 | 原生执行域串口 | `eeb96a763e29b436b036b76a0196253764db8dde4663e9a6f0232fedba46d527` |

## 后续

本次覆盖初始进程或直接子进程的单主线程换图。多线程直接替换、从信号处理函数
换图、相对路径、脚本解释器、嵌套 fork 与完整 SIGCHLD 仍有缺口。下一步可将
文件动作、失败回传和父子同步组成 posix_spawn 的客体场景，先核对 glibc 的
clone 参数及所需权限。回滚时先退出实例，成对更换 launcher 与 broker，旧内核
可通过完整查询失败关闭换图路径。

# BT-06 · 单 vCPU 的 native CPU 记账验收

把既有 CPU 时间探针接入普通 BIOS/ATA 系统。运行器核对系统清单及完整的
native SDK，记录探针、编译器和 QEMU 摘要，并在一个 QEMU TCG 客体内
连续执行两次。每次均检查进程、完成记录及物理页计数恢复到启动后的基线。

探针要求 sys89 提供可用的 TSC 计数粒度，执行计算后观察进程的 user/system
时间增长，并与单线程进程的当前线程时间对照。挂起 100 ms 后检查独立墙钟继续
前进且挂起时间没有算作 CPU 时间。子进程通过 pipe 报告计算完成，父进程在成功
wait 前后检查子 CPU 归因，再次 wait 不能重复累加。最后用前后两次 sys89
快照夹住 native newlib 的 `times()` 和 `clock()`，检查子时间与 tick 换算，
以及 `clock()` 的自身时间口径。

```sh
python3 scripts/build.py --output-dir build/system --quiet-demos-on-launch
python3 tests/cpu_time_guest.py --system build/system --output build/bt06_cpu_time
```

`python3 tests/cpu_time_host_test.py` 通过，探针使用 GCC 16.2.0 和此前构建的
普通 native SDK 交叉链接为 ELF64 EXEC。该链接检查未启动客体。运行器覆盖
普通单线程 SDK 的接口，pthread CPU 时钟仍由宿主桥接回归覆盖。计数粒度
代表接口分辨率，实际硬件准确度及多核计时未测。

实际从 `334c48bd046289e36f8bed2dc400868852bf788d` 重建普通 BIOS/ATA 镜像
`75bacd35940805e9`，在 QEMU 11.1.3 TCG 单 vCPU 上通过两次探针执行。
两次挂起的墙钟增量均为 100 ms，记入的 CPU 时间分别约 3.09 和 2.61 ms。
子进程 user/system CPU 时间在成功 wait 后出现并只累加一次；进程、完成记录、
物理页基线两次均恢复。实际回执见[报告](../reports/bt06_native_cpu_time_20261203/guest.json)，
输入和串口记录由[证据清单](../reports/bt06_native_cpu_time_20261203/manifest.json)校验。

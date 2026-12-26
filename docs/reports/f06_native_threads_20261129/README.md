# F06 native 128 线程：修复后客体证据

状态：**通过**。QEMU TCG、单 CPU、512 MiB；生产输入为
`0298e2b16f3f53494ca1dc788e98916e9af8e552`。普通系统build
`8e9c2c6d63fbe97c`，显式mode 2 supervisor系统build `e727bf3f3fbe1897`。
原始runner report、manifest、串口和QEMU日志保留；构建命令与生产树见
`build_binding.json`，公开目录由顶层 `manifest.json` 绑定。

## 实际观察

| 项目 | 结果 |
| --- | --- |
| 运行内核容量查询 | mode 2、128线程显式选择并通过sys21有效上限核对；旧mode 0不覆盖选择 |
| 并发 | 127个TLS worker与12个子进程并存，共18进程、145线程 |
| 地址与生命周期 | 高地址TLS和真实stack_bounds、guard copyout拒绝、reservation abort、join/detach和旧TID拒绝 |
| 精确回收 | worker退出后user页、内核栈、thread records、结果与物理可用页均回基线，包含空PT/PD/PDPT |
| 实际guard fault | 子进程pid 82、tid 339发生vector14，地址 `0x00002200007efff8`；父进程wait返回的地址/终态与串口匹配 |
| 强制取消 | 另一子进程实际拥有128条活线程后被父进程cancel，wait为killed，任务/完成记录/线程/物理页精确恢复 |
| 其他回归 | 64进程满额（58新子进程+基线6）、三次超限失败原子、旧PID拒绝，48独立文件、FD255、耗尽/复用/CLOEXEC/alias均通过 |
| 最终状态 | 6进程、6线程，reserved=0、results=0，supervisor退出并回收 |

runner在运行前后核对源码、SDK、supervisor和ISO；只接受既有pid 5启动fault
与上述唯一guard fault，其他fault一律拒绝。首轮发现的页表回收失败保留在
[首次尝试](../f06_native_first_attempt_20261129/README.md)，修复的共享页表/COW
host证明见 [回收回归](../f06_thread_reclaim_host_20261129/README.md)。

本runner的 `expanded_glibc_pthread_guest=not_run` 仅表示其自身不执行GNU程序；
GNU128线程的独立实际结果见 [pthread客体](../f06_pthread_threads_20261129/README.md)。
构建时清单的 `guest_qualification=not_run` 未回填；独立runner顶层结果为passed。
本次不覆盖共享在线GNU128线程组合、SMP、长时压力和物理硬件。

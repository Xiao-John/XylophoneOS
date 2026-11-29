# F06 GNU pthread 128 线程：客体证据

状态：**通过**。匹配静态GNU SDK和生产树
`0298e2b16f3f53494ca1dc788e98916e9af8e552`，普通系统build
`8e9c2c6d63fbe97c`，QEMU TCG、单CPU、512 MiB。GNU SDK从锁定glibc 2.44源码
独立构建；kernel页表回收修复后，runner核对其实际input map完全不变，复用
原manifest与产物，没有重写构建来源或沿用另一SDK的资格。

## 已完成的客体验收

公共 `<xos/thread.h>` 显式选择mode 2/128；mode 1的128请求与mode 2的129请求
被拒绝。每轮同时创建127个GNU worker，加主线程达到128；超限pthread_create
返回EAGAIN、输出pthread_t保持、线程/页/内核栈账目不变。首次reservation后
修改limit或退回低arena被拒绝。

| 场景 | 重复与结果 |
| --- | --- |
| join | 127个同时存活worker，返回值、TLS/errno/TSD destructor、name、stack/guard属性、旧TID拒绝与精确回收通过 |
| detach | 同时混合创建时detached与事后pthread_detach，127个worker全部完成TSD清理与精确回收 |
| sleep interruption | 127个worker同时具有真实sleep ticket，逐项interrupt后nanosleep返回EINTR，join和精确回收通过 |
| 重复性 | 上面3轮在全新进程中执行2次，共762个高地址worker生命周期；每次峰值128 |
| 旧profile | 原G3四线程公共pthread套件与16轮detached回归均通过 |
| 外部资源观察 | 每次程序退出后都恢复 free=129482、tasks=3、completions=1，与启动前baseline相同 |

`pthread_cancel`在活线程上仍明确返回ENOTSUP，且errno保持。sleep ticket中断
与native整个进程cancel是分别验收的操作；不宣称POSIX线程取消已实现。
native硬件guard fault与128线程进程cancel的结果见
[native客体](../f06_native_threads_20261129/README.md)。

## 证据与发布形式

`report.json`、各次运行log、完整serial和QEMU log均为原始runner输出。
`guest_manifest.json`保留原始完整产物清单；顶层 `manifest.json`校验本公开
平面目录。ELF、object和内部build-log原字节保留在原运行目录，其摘要仍在
原始清单与report中；本目录不把未公开字节伪列为可本地校验的文件。

`build_receipts.json`是目标编译receipt的可移植投影：编译器位置和worktree
前缀替换为 `${XOS_CC}`、`${XOS_REPO}`，原receipt摘要、工具/源/产物摘要、
参数顺序与exit code保留。`build_binding.json`记录生产树、SDK input-map摘要
和复现入口。构建receipt的guest字段仍是构建时的not_run；实际资格由独立
runner的passed与双端source/artifact检查给出。

共享在线GNU128线程客体组合、SMP、长时压力和物理硬件未由本次覆盖。

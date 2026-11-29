# F06 显式 128 线程：host 验证记录

状态：**host 通过；本记录不包含目标 guest 通过声明**。基线为 F05 本地提交
`e02f0803`。`report.json` 绑定本次实际输入；`manifest.json` 绑定报告与原始日志。
旧的 4/32 线程资格与历史证据保持原样。

## 已运行

| 入口 | 证据 | 范围 |
| --- | --- | --- |
| `tests/task_capacity_host.py` | `capacity_ordinary.log` | 12 组；生产 owned records/分配/回收/sys21/52/38/40 路径，127 worker 同时预留，高地址 TLS/stack/guard、超限输出不变、配置冻结、旧 TID 拒绝与精确页/VMA 回收 |
| 同入口 `--sanitize` | `capacity_asan_ubsan.log` | 同一生产输入，ASan/UBSan 通过 |
| `tests/kernel_copyout_host_test.py` | `copyout.log` | 真实 allocator、页表和 copyout 事务；高地址显式 profile gate、copyin/copyout、未映射 guard、跨界和整数溢出拒绝；原 pipe/device/tasklist/COW 用例仍通过 |
| `tests/glibc_g1_thread_name_test.py` | `glibc_names.log` | 128 条真实 GNU name/attribute 记录，名称继承、精确耗尽、旧身份、fork reset 和复用 |
| `tests/glibc_g1_thread_tls_test.py` | `glibc_tls.log` | 保留原 TLS 初始化与启动回滚；online DTV 128 reserve、满额拒绝、cancel、retire、单次 drain、复用，普通与 ASan/UBSan 通过 |
| `tests/glibc_sleep_ticket_host.py` | `glibc_sleep.log` | 128 条实际 sleep ticket 同时占用、额度拒绝、过期/重复/旧身份和回收，普通与 ASan/UBSan 通过 |

host 的 process/thread fixture 使用提取的生产代码，但物理页分配和 privilege
边界是测试端口；真实页表 fixture 替换 CR3/TLB 与物理地址转换。GNU TLS 测试
使用上游结构的测试替身与分配回调，不等同于目标 GNU 动态装载器运行。LSan
未运行；内核拥有页和表的精确回收由独立账本断言，不拿它冒充 LSan 结果。

## 目标验收入口与边界

`scripts/build_task_capacity_probe.py --thread-limit 128` 用匹配 native SDK 构建
并绑定 mode 2 supervisor 和嵌入子映像。`tests/task_capacity_guest.py` 校验
实际 128 线程、高地址 TLS/stack、reservation abort、join/detach、真实 guard
fault、128 线程子进程强制取消和精确回收。默认参数仍走原 32 线程入口。

`tests/extended_threads_guest.py --system-build … --glibc-build … --output …`
编译并运行公共 GNU pthread 128 线程 fixture，包含 join、detach、127 个同时
sleep ticket 中断、TLS/TSD、name/stack/guard 属性和 EAGAIN 原子性，并回归
原 4 线程程序。目标结果需单独保存新源码/SDK/镜像/串口绑定；这里不预填通过。

`pthread_cancel` 的公开错误仍是 `ENOTSUP`。sleep interruption、未启动 native
reservation abort 和整个受控进程取消分别验证，不宣称 POSIX 线程取消完成。
共享在线 GNU 128 线程客体组合、SMP、长期压力、实机均未由本记录覆盖。

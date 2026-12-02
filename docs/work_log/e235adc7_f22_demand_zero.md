# e235adc7 · F22 匿名按需清零

公开基线 `d9b0d0b6`。普通 native sys67 op7 为自身尚未提交的匿名保留区设置 R 或 RW。
它只登记区域，CPU 首次合法缺页时分配零页。内核读取未触页输入时合成零，保持源页
未驻留。输出与普通 COW 共用有界事务，先验证完整范围与保留额度，再准备物理页和
页表。准备失败撤回额度和页。DMA、MMIO、grant 等在同一调用内的其他映射检查包含暂存额度。
[匿名 VM 契约](../contracts/anonymous_vm.md#f22-匿名按需清零)

已保留逻辑权限与真实驻留计数，覆盖隐藏页、显式 commit、decommit、unmap、fork
与 exec 生命周期。对已触和未触的只读按需页，显式 RW commit 均按旧保护错误拒绝。
等待字只有在确认进入等待后才持有驻留页和 pin。在未触页上唤醒且没有等待者立即返回零。

## 验证

```sh
python3 tests/cow_runtime_host_test.py
python3 tests/kernel_copyout_host_test.py
python3 tests/foundation_vma_host.py --sanitize --out build/f22_demand_vma
python3 tests/kernel_process_wait_race_test.py --sanitize --output build/f22_demand_wait
python3 tests/ipc_v1_delegation_host_test.py --sanitize
python3 tests/ipc_v1_query_compat_test.py
python3 scripts/build.py --output-dir build/f22_demand_zero
python3 tests/f22_demand_zero_guest.py --system build/f22_demand_zero --output build/f22_demand_guest
python3 tests/f21_vm_pressure_guest.py --system build/f22_demand_zero \
    --output build/f22_demand_pressure --require-zero-page-release
python3 scripts/build.py --vm1-probe --output-dir build/f22_demand_zero_private
XOS_QMP_TRANSPORT=pipe python3 tests/vm2_pages_acceptance.py \
    --system build/f22_demand_zero_private --output build/f22_demand_zero_private_guest
```

宿主真实 COW、copyout、VMA、等待、IPC 委派及兼容均通过。COW、copyout 与等待
夹具在 macOS 通过 x86-64 兼容执行，用实际映射后校验地址的 mmap hint 保留低地址
夹具约束，并用 unlink 后的临时文件替代 Linux memfd；各内核页表和页额度实现走
生产源码。VMA 生命周期与多进程等待还通过 ASan／UBSan。

普通镜像通过七组。CPU 首次访问、混合驻留和未触页的跨页管道、非法尾页、树额度
耗尽、权限一致性、等待及 fork 回归通过。错误期望值和无等待者的唤醒保持页未驻留。
确认实际进入等待后，写保护和 decommit 都因 pin 被拒绝，唤醒退出后回收。
R 写入、NX 和 decommit 后访问故障 PID 与确切地址一致。F21 的预算、真实物理耗尽
和零页回收路径复跑通过。

私有镜像 VM2 通过 10 项，覆盖 4 TiB 稀疏区间、4097 页整段释放、权限及取消。
完整注入扫掠未运行。

| 绑定项 | 普通 | 私有探针 |
|---|---|---|
| 构建 ID | `1f94a14794bb70c4` | `330e786961594b4f` |
| 系统清单 SHA-256 | `0d8842d83e25fb7035600bde30b80b619d10899a37ede31186fd8caf80cd4179` | `c40b987123d3b9d739f7a3efe28352b8866fbd5150fa1bcad35b60617081aaf1` |
| ISO SHA-256 | `02b0d74334416d7f2c25547ffd570004b9e06e9cd1dce47a9b76de8f4754e5ab` | `7d9b7ea906d4bcf4b047723a15d72efdc449b5cdf31c7bea06751d209098f5c8` |

运行输入 `c2424ea2`，每套 2544 项源码和 329 项产物均通过绑定。QEMU 11.1.2，
单 vCPU，TCG，串行执行。F22 共用外置区采样峰值 `271092 KiB`，零容器。
[客体回执及可逆 gzip 串口](../reports/f22_demand_zero_20261202/manifest.json) 使用
平铺索引。原生 D1 接入、文件按需填页、libc mmap 和 ECS 整机属于后续验收。

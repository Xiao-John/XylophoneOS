# F06 空页表回收：真实 PTE 回归

状态：**host 通过**。这是首次128线程客体精确资源恢复失败后的修复验证，
不能替代修复后的目标guest。失败记录保留在
[首次客体](../f06_native_first_attempt_20261129/README.md)。

生产 `release_thread_range` 在解除每页映射后调用原有
`vm_prune_empty_page_tables_in`。该函数只释放已经没有有效子项的owned用户
PT/PD/PDPT，不清空仍有其他映射的表，不更改guard的VMA所有权规则。

`tests/kernel_copyout_host_test.py` 使用真实allocator、PTE、COW引用和生产
thread teardown/decommit/release-owner函数；CR3/TLB、物理地址转换和
process到ledger索引为测试端口。`real_pte.log` 原样记录：

- 退出worker的stack与TLS叶表释放，实际页计数精确减少；共用上级表的另一个
  活worker仍可查询到同一物理页和权限。
- image与anonymous映射、提交状态和物理页保持；最后worker退出后，仅空的
  high-arena PT/PD/PDPT一并回收，其他root继续可用。
- TLS页由COW child持有时，退出owner释放引用后从2降至1，child仍为只读、
  内容不变；销毁两边后所有物理页回到基线。
- guard ledger直到对应owner释放前保持，其他worker的guard不被连带删除。

`tests/task_capacity_host.py` 同时重跑普通与ASan/UBSan，各12组通过，覆盖
128满额、失败原子性、abort/ID复用和旧profile。源码摘要见 `report.json`，
输出见 `ordinary.log`、`asan_ubsan.log`；LSan未运行。修复后的目标系统须从
新的生产树重建，GNU SDK仅在实际输入摘要完全不变时复用。

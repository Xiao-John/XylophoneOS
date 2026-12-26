# F22 · VMA 查找与批量回收后的 native 客体回归

用锁定的 XOS SDK Preview 2 构建源码 `16585464af785d8c52b3298fd73ea145da0352bc`
的普通 x86-64 BIOS/ATA 系统，已包含 #533 和 #534。构建 ID
`8ae9d68aae0d4464`。两套验收共享此系统，在 QEMU 11.1.3 TCG 各启动一次。

VMA 容量的五项检查通过。sys67 查询返回 256 个匿名片段槽和 512 个其他
片段槽，与系统和 SDK 声明一致。覆盖严格请求边界、copyout 原子性、片段
耗尽回滚、合并和拆分。运行前后空闲页为 129467，任务为 3，完成记录为 1。

独立文件分页器的八个场景通过，包括正常缺页、冷映射解除、热映射退出、
写入、执行、超时、客户端退出与分页器退出。每个场景均恢复空闲页、任务、
完成记录、IPC 和 Files 基线。两套客体验证均未测量耗时。

```sh
python3 scripts/build.py --output-dir build/f22_guest_system --quiet-demos-on-launch
python3 tests/foundation_vma_capacity_guest.py --system build/f22_guest_system \
  --output build/f22_vma_capacity_guest
python3 tests/f22_file_pager_guest.py --system build/f22_guest_system \
  --output build/f22_file_pager_guest
```

[VMA 报告](../reports/f22_native_vma_regression_20261203/vma_capacity.json)的宿主
命令路径已模板化，`policy.guest_qualification` 是构建声明，`status` 是本次
客体实跑结果。[分页器报告](../reports/f22_native_vma_regression_20261203/file_pager.json)、
两份原始串口压缩档和[来源记录](../reports/f22_native_vma_regression_20261203/provenance.json)
均由[平铺清单](../reports/f22_native_vma_regression_20261203/manifest.json)校验。

# FS-03 · 单簇 FAT16 与文件身份的 native 客体验收

以主线 `24eafd6a460ec6b45c09a7d74d0226ab03382f9a` 为源码，使用锁定的
XOS SDK Preview 2 构建普通 x86-64 BIOS/ATA 系统 `b1cd5f923df06bb7`。
在 QEMU 11.1.3 TCG 中启动三次，分别运行 Xsh 文件身份、只剩一簇的 FAT16
和独立 retained-pin 回收。默认 Unix socket 在当前宿主受限，复跑使用仓库
已有的 QMP 管道传输。dash 多层继承与 FS-07 客体耗时未运行。

- 近满 FAT16 的 `ftruncate` 与定位写返回 ENOSPC，保持原长度、偏移和内容。
  只写入剩余空间时返回实际写入量。满盘 rename 保留两端，释放簇后原子保存
  成功，旧 fd 继续持有原文件。
- 普通 Xsh 覆盖共享 inode、打开后 rename/unlink 和同名重建、空目录替换、
  活动 cwd 随改名移动，以及 fork、spawn 和同 PID exec 继承。retained-pin
  用例在同一组和独立启动中均通过。
- 三次运行后空闲页为 129548、任务为 2、完成记录为 0，与各自基线一致。
  独立 retained-pin 运行的 Files 会话、句柄、描述、对象、closing 和 pinned
  计数也恢复，recovery_failed 保持 0。

```sh
python3 scripts/build.py --output-dir build/fs03_guest_system --quiet-demos-on-launch
XOS_QMP_TRANSPORT=pipe python3 tests/file_identity_guest.py \
  --system build/fs03_guest_system --report build/file_identity_guest/guest.json
XOS_QMP_TRANSPORT=pipe python3 tests/file_identity_guest.py --retain-pin-only \
  --system build/fs03_guest_system --report build/file_identity_retain_pin/guest.json
```

[完整报告](../reports/fs03_native_file_identity_20261203/guest.json)、
[独立 retained-pin 报告](../reports/fs03_native_file_identity_20261203/retain_pin.json)
和[输入清单](../reports/fs03_native_file_identity_20261203/inputs.json)与原始串口
压缩档一并由[证据清单](../reports/fs03_native_file_identity_20261203/manifest.json)校验。

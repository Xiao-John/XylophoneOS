# 3cd23d43 MWH 子进程与独立 Ubuntu 对照

2026-12-27。基于[第二轮进程客体](95a3c54b_mwh_linux_processes.md)和
[进程契约](../contracts/mwh_linux_processes.md)，用 QEMU 11.1.2 TCG 在单核和
四核各启动一份 x86-64 Ubuntu 5.15.0-25-generic。两个独立客体使用 384 MiB
内存、无网卡和相同的临时 initramfs。宿主为 macOS arm64、Python 3.12.15。

## 重放和输入

在仓库根先按进程工作记录生成每档 XOS 的运行目录。保留原生和 Linux
可执行文件、两份构建回执、进程报告和串口。下列命令以 RUNTIME 指向同一
Ubuntu 运行库，GUEST 下的 f1、f4 为两个原始目录，OUT 为独立的输出目录。
首次使用需要 ar、zstd 和锁定的两个 Ubuntu 包。缓存已有时可省去下载选项。

```sh
python3 -B tests/mwh_linux_control_inputs.py --packages "$OUT/packages" \
  --output "$OUT/boot" --fetch
for n in 1 4; do
  python3 -B tests/mwh_process_linux_control.py --guest "$GUEST/f$n" \
    --inputs "$RUNTIME" --kernel "$OUT/boot/vmlinuz" --busybox "$OUT/boot/busybox" \
    --output "$OUT/linux_$n"
done
```

[输入锁](../../tests/fixtures/mwh/linux_control_inputs.json)记录 Ubuntu 包和版权页。
[准备器](../../tests/mwh_linux_control_inputs.py)核对原包、成员及引导文件。
[运行器](../../tests/mwh_process_linux_control.py)在启动前后逐项重放 XOS 串口，
复核 13 条命令、实际 CPU、PID、阻塞和重入、每例资源回收、回执与二进制。
Linux 在客体内回读探针、解释器和 libc 的完整 SHA-256，依次执行七个共同模式。
同一套 [newc 写入器](../../tests/mwh_linux_initramfs.py)还用于
[独立 Xvfb 对照](4d2611d1_mwh_x11_linux_reference.md)。

| 输入 | SHA-256 |
| --- | --- |
| XOS 原生 MWH | `9c10e60340d6e21b1f8a16618e963a109315880b7d678dcad4de0efc6b2d7547` |
| 双方进程 ELF | `6eea5669255d24109fe0eeaaf226376552e17750b84e9a5010fe5305e6761b4e` |
| 双方 ld-linux | `a87fec14aeedb537d0b2a80c6a3308b82e774d86541dff4654a75ab1fd22df0a` |
| 双方 libc | `4ebb1967c395ca547dcfeaeeab7a2819724604a331aede44e8a749a7e1a4628e` |
| Ubuntu 内核 | `f429529f3a54a26a737f8ff8d4087702e88218fe906da91fdc80c76a225ae31b` |
| BusyBox | `3651ed178198a66aeae5a7eb10d41aa5525efd14659343eb53c00fa77a087ca5` |
| initramfs | `9b38d944989f5a7aa697c2b4e9e669573fc3c499e82ba132ecd812f9806f0f1f` |

## 结果

两档均有 raw、glibc、pipe、status、memory、fault、long 七个有序 PASS 及
退出 0。原始 fork 和 glibc fork 均由子进程报告身份，管道和 eventfd 双向
交接，正常退出 139 和 SIGSEGV 可区分，私有页隔离及睡眠 32 秒后领取状态均通过。
reap、capacity、scope、orphan 按 XOS 行为单独验收。当前控制范围限单线程
父进程和一层子进程。后续覆盖 execve、代际切换及跨进程共享映射。

每档另拒绝七份 Linux 损坏日志，分别重复入口、改非零结果、删子身份、错置模式、
删结束标记、重复 CPU 和替换 ELF 摘要。另五份重新绑定串口摘要的 XOS 损坏
样本分别删除成功标记、修改等待选择器、资源、命令和 CPU，全部拒绝。

[公开串口](../reports/mwh_process_control_1227/manifest.json)统一 LF，并去除
行尾空白。XOS 原始摘要在进程记录第二轮表中。Linux 原件摘要如下，关机时间
随重跑变化。

| vCPU | XOS | Ubuntu | Linux 原始串口 SHA-256 | Linux 原始报告 SHA-256 |
| --- | --- | --- | --- | --- |
| 1 | [13/13](../reports/mwh_process_control_1227/xos_1.txt) | [7/7](../reports/mwh_process_control_1227/linux_1.txt) | `5d601a38cde464e5db0cade35a92fe6369902159753732a96e8354f4bc7cad6f` | `99e25df2c097c34f66672e5090eba8245c39b14aa99409d4a5689a1b05e2a8de` |
| 4 | [13/13](../reports/mwh_process_control_1227/xos_4.txt) | [7/7](../reports/mwh_process_control_1227/linux_4.txt) | `8e67666b17178480c471080f041697d98655a87d477e6a24f6dea154de0d363f` | `508879b708e8ca0cb15a34afd2914c0b89bd52f469f123a0a2dfcd85b0d43534` |

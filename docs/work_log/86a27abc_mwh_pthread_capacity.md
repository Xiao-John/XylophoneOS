# MWH F13-C9 · 真实 pthread 的线程树容量与信号重启

开发基线为 #649 的 `668184f7`。本阶段维护 MWH broker 的预算诊断、Linux 线程契约、容量探针、动态客体门与相应工作流和报告。按普通应用既有预算，核对满载时被中断的 futex、SA_RESTART 重入、双队列唤醒、逐线程退出和额度复用。

## 结果与边界

- 执行源 `234fee0f5b00360adec24132d62abfd4eae5323c`，系统和 SDK build `01d5bc6e6a9ec819`。
  [报告及原始串口](../reports/mwh_pthread_capacity/README.md)逐例记录回收与真实等待。
- 最初用上一阶段单核系统尝试主线程加 127 个工作线程。第 126 个工作线程因
  EAGAIN 创建失败，Linux 应用退出 2。保留自有探针源码、二进制摘要和原始串口，
  原始预跑未采集末尾资源快照。核查应用树累计配额后在 broker 增加 sys87 只读
  诊断，继续使用原普通应用预算。正式探针先达到原拒绝点，再验证失败后的进展。
- 正式单核、四核各 20/20。3 进程满 128 线程时，目标主线程与 125 个工作线程
  同时存在。两地址初始入队 63/62，三个 SIGUSR1 命中 TID 2、65 和 126。
  每次处理函数返回后实际重新进入对应字等待。一次条件唤醒领取 125 人，
  每个工作线程有独立的 clear_child_tid 地址，额外创建失败未消耗 TID。
  全部 join 后 TID 127 创建并退出。所有案例逐一恢复空闲页、任务和完成项。
- [CI 48948387454](https://github.com/Xiao-John/XylophoneOS/actions/runs/48948387454)
  以合并树 `ad1d0c113ade8f27c6ec7acc0ef545d6bb42d042` 再次通过动态各 20/20，
  原生单核 45/45 和四核 38/38。原生本地未重跑。两组 Linux 对照都用各自单核
  所用 ELF，额外线程均创建成功。复核四份串口，每份的八个独立负例均被拒。
- 宿主 ASan/UBSan、ABI 文档和先前短写样本回放通过。全库许可检查仍在
  基线 `tests/f25_wait_handshake_model.py` 缺少 SPDX 处失败。
- 64 KiB 栈、4 KiB 保护区属于本次负载。四核仍限制同进程在一个 CPU 上执行。
  真实微信容量、登录后角色、同进程并行及 128 个目标线程未验收。
  下一步在普通信号等待中区分同步领取、超时与其他信号中断。

## 复核

本地 Python 3.12.15、GCC 16.2.0、Binutils 2.47.20260726、NASM 3.02、
Clang 21.0.0、QEMU 11.1.2。CI 固定 QEMU 11.1.3。Ubuntu glibc 2.35
及官方头文件、CRT 采用原锁定输入。额外本地 Linux 对照用 QEMU 启动
Debian 6.12.117，内核 SHA-256 为
`14159c607ad9762133db41e479dafecde1d6a5fe715a8d65d292a3262e4b6bed`。
输入、执行源和系统、探针、证据摘要见同目录报告及索引。

```sh
python3 tests/mwh_linux_threads_host.py --sanitize
python3 tests/mwh_context_frames_host.py --sanitize
python3 scripts/build.py --output-dir build/mwh_capacity_v1_system
for cpus in 1 4; do
    python3 tests/mwh_dynamic_guest.py --system build/mwh_capacity_v1_system \
        --output "build/mwh_capacity_v1_dynamic_$cpus" --cpus "$cpus" --signals --async-signals --thread-capacity \
        --inputs build/mwh_signal_snapshot_inputs --thread-inputs build/mwh_signal_snapshot_thread_inputs
done
python3 scripts/license_audit.py --build build/mwh_capacity_v1_system
```

```sh
python3 tests/abi_doc_consistency.py
python3 tests/mwh_dynamic_output_test.py docs/reports/mwh_signal_output_replay/ci_failed.serial.txt
python3 docs/reports/mwh_pthread_capacity/replay.py
python3 scripts/verify_evidence_index.py docs/reports/mwh_pthread_capacity/manifest.json \
    --field files --paths-root docs/reports/mwh_pthread_capacity
```

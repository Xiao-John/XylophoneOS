# c7b7973d 受控子进程字等待和定时停驻

2026-12-27。Linux 子进程需要在读管道等系统调用中停驻，代理才能继续处理父进程。
[受控进程契约](../contracts/mwh_controlled_processes.md)允许已发布的单上下文子进程
使用原有等待接口。核心绑定和 x86-64 分派共用 supports_waits，保留创建新线程的原限制。
本组沿用现有 ABI。

在 998f3bbf 的独立快照覆盖两个执行域实现与两份测试。macOS arm64，
GCC 16.2.0，QEMU 11.1.2 TCG，x86-64 BIOS。

```sh
python3 -B scripts/build.py --quiet-demos-on-launch
for cpu in 1 4; do
  XOS_QMP_TRANSPORT=pipe python3 -B tests/mwh_execution_domain_guest.py \
    --integration --system build --cpus "$cpu" --output "build/waits_$cpu"
done
```

两轮各 52 项全部通过。process_normal 内子进程拒绝第二线程，执行无等待者唤醒、
私有字更新、比较不等、无限期字等待和无限期时限等待。两次中断均核对事件类型、
绑定、身份及旧 token 失效。两份串口均记录 `F13_PROCESS_WAITS 141 193 2`。
单核及四核每项结束的基线依次为 129366/3/1 和 129365/3/1（空闲页、任务、完成槽）。

| 输入 | SHA-256 |
| --- | --- |
| 系统源码 | `14c9c62103312342ed67b76d3bcc053f3a46d3a984af00382a67db60a099927a` |
| ISO | `ef7c02d2faa70aaa2d40bb23469b0f564410c7fa7999fe260059e7b6a676d744` |
| SDK manifest | `e1b51d583761d7dbb15e98ac45514e0774e69eedf30af42ec4b6dbf0d3ebf699` |
| 受控进程 ELF | `e4a59eb760f8c56c407f13431e01d0e3fda4d2912fdb1f4cc4660a019dbf6440` |

后续由 Linux 进程消费者验证跨进程读写、退出及 wait4 重入。这里仅测执行域机制。

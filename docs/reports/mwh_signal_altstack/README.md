# MWH F13-C5 · 备用信号栈验收

本地执行源 `162946c11a47253716fa003ca4145bc72384e262`。CI 执行合并树
`97acbbb0e26778d54a13bbad48f575fe4f46c39c`，与执行源 Git 树一致。
系统与 SDK build 均为 `29d7b23ebcba72b9`，两端的 SDK 清单和探针 ELF 分别绑定到对应报告。
[CI 运行](https://github.com/Xiao-John/XylophoneOS/actions/runs/48942436034)的归档
`16602824497` 经 SHA-256 与 ZIP CRC 核对。原始归档 SHA-256 为
`3cdd7520df5c36f245938957f21c80ccdffc1dabbda7b6f884180a83c220dcd9`。

| 环境 | 动态套件 | 原生回归 | 空闲页 / 任务 / 完成项 |
|---|---:|---:|---|
| 本地 1 CPU | [15/15](dynamic_1.json) | 未运行 | 129328 / 3 / 1 |
| 本地 4 CPU | [15/15](dynamic_4.json) | 未运行 | 129327 / 3 / 1 |
| CI 1 CPU | [15/15](ci_dynamic_1.json) | 39/39 | 129328 / 3 / 1 |
| CI 4 CPU | [15/15](ci_dynamic_4.json) | 32/32 | 129327 / 3 / 1 |

各套动态用例逐例恢复资源基线。备用栈探针观察 32 次 sigaltstack、九次递送与九次
返回。普通和 SS_AUTODISARM 两种模式下 SIGUSR2 嵌入 SIGUSR1，内外层栈地址
均落在同一 64 KiB 注册区，内层地址更低。探针还检查 pthread 隔离、当前栈
保护、栈上修改拒绝、普通线程栈编辑及无效编辑。只读栈用例在写帧失败时
以 139 结束，后续 /bin/true 正常运行。[四核串口](ci_dynamic_4.serial.txt)

重启探针 ALTSTACK 分项在开启 SA_ONSTACK 与 SA_RESTART 的线程上观察到两次
等待中断、两次回退和三次实际入队，最终由普通唤醒返回 0。两份 CI 探针分别以
同一 ELF 在 Linux 的锁定 loader 和 libc 上运行。[备用栈对照](ci_altstack_linux.txt) ·
[重启对照](ci_restart_linux.txt)

## 保留的失败

- `8d2b4128` 的 Linux 备用栈对照以 50 退出。按实测的 Linux 6.12 x86-64
  恢复顺序将 uc_stack 校验移到恢复 GPR 前。[报告](ci_8d2b4128_failed.json) ·
  [Linux 输出](ci_8d2b4128_altstack_linux.txt)
- `590f0d9e` 的单核只读栈实际以 139 退出，诊断分段输出被交错，标记校验失败。
  将短诊断改为单次写入后重新验收。[报告](local_590f0d9e_failed.json) ·
  [原始串口](local_590f0d9e_failed.serial.txt)

宿主 ASan/UBSan 通过。许可审计在基线 `tests/f25_wait_handshake_model.py` 缺少
SPDX 标识处失败。[宿主日志](host.txt) · [许可日志](license.txt)

[契约](../../contracts/mwh_linux_signal_frames.md) ·
[工作记录与复现命令](../../work_log/f7f7f092_mwh_signal_altstack.md)

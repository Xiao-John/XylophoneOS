# MWH F13-C7 · pause 与 rt_sigsuspend

本地执行源 `3bbb62916d6091872394bf5f3fa6143f1480999b`。CI 执行合并树
`de0d48b78e091885613409ed65771766e613d3c0`，与执行源 Git 树一致。
系统与 SDK build 均为 `51e30fb9a8d2c95a`，两端的 SDK 清单和探针 ELF 分别绑定到对应报告。
[CI 运行](https://github.com/Xiao-John/XylophoneOS/actions/runs/48944256019)的归档
`16604037443` 经 SHA-256 与 ZIP CRC 核对。原始归档 SHA-256 为
`2d6578a0b122d741c370760b4283767994b6c766543082a0d5775e2b9c5e37e2`。

| 环境 | 动态套件 | 原生回归 | 动态基线 空闲页 / 任务 / 完成项 |
|---|---:|---:|---|
| 本地 1 CPU | [18/18](dynamic_1.json) | 未运行 | 129328 / 3 / 1 |
| 本地 4 CPU | [18/18](dynamic_4.json) | 未运行 | 129327 / 3 / 1 |
| CI 1 CPU | [18/18](ci_dynamic_1.json) | 42/42 | 129328 / 3 / 1 |
| CI 4 CPU | [18/18](ci_dynamic_4.json) | 35/35 | 129327 / 3 / 1 |

本组新增的三种场景均使用带 SA_RESTART 的真实 glibc 信号动作，调用返回
EINTR。每组动态套件记录 SIGUSR1、SIGUSR1、SIGUSR2、SIGUSR2 四次递送及
相同顺序的 rt_sigreturn。只有第二、第三个线程实际挂起，原始记录见
[四核串口](ci_dynamic_4.serial.txt)与[同 ELF 的 Linux 输出](ci_suspend_linux.txt)。

- 预先挂起的 SIGUSR1 在换掩码时立即递送。无需进入内核等待队列。
- 临时屏蔽 SIGUSR2，再由本实例发送进程定向的 SIGUSR1。处理函数核对
  活动掩码与帧中原掩码，确认 SIGUSR2 仍挂起。编辑帧保留屏蔽，显式解除时
  才递送一次延迟信号。
- pause 保持原掩码，忽略 SIGWINCH，收到 SIGUSR2 后退出。参数错误与无效
  地址返回 EINVAL 和 EFAULT，原掩码保持有效。

每个动态用例结束后重新量取表内三项资源。宿主模拟覆盖通知被丢弃后的再次等待、
首次或再次入队失败的掩码恢复，见[宿主检查](host.txt)。该资格仍限受控实例内
普通信号和当前的组内单 CPU 调度。跨进程信号、实时队列与线程取消留待后续。
[完整许可检查](license.txt)仍报基线文件缺少 SPDX。

本地补充在 QEMU 内用 Debian Linux 6.12.117、锁定的解释器和 libc 运行本地单核
套件的同一探针 ELF，见[输出与摘要](local_suspend_linux.serial.txt)。CI 对照使用
该次 CI 构建出的 ELF，二者分别核对。

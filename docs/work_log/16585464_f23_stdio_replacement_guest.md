# F23 · 引用满额时替换标准流的客体验收

普通 native 进程先把子进程的 pipe 引用填到 16 个（14 个私有引用、stdout 和
stderr），并通过 sys90 确认总数。再增加一个 stdin 引用因容量被拒，把读端接到
stdout 因方向错误被拒。两次失败后原 stdout 写端仍存活，引用数保持 16。随后
在满额时原位替换 stdout，通过读端观察旧写端的 EOF，并在新 stdout 和 stderr
依次关闭后观察新写端的 EOF。创建域 pipe 额度随最后一个引用释放而回落，
测试结束后归零。

使用 checksum 锁定的 XOS SDK Preview 2 构建候选提交 `16585464af785d8c52b3298fd73ea145da0352bc`。
在 QEMU 11.1.3 TCG 的普通 native x86-64 BIOS/ATA 系统运行整组 F23。
系统构建 ID 为 `8ae9d68aae0d4464`。七种 transfer 场景通过，旧等待者
token 验证、创建者退出后的别名、八个进程占满 64 个对象、超额拒绝和释放后
重试也通过。测试前后空闲页均为 129548、任务均为 2、完成记录均为 0，
IPC 与 Files 计数恢复。该镜像未启用可选 lwIP。

```sh
python3 scripts/build.py --output-dir build/f23_guest_system --quiet-demos-on-launch
python3 tests/f23_pipe_objects_guest.py --system build/f23_guest_system \
  --output build/f23_guest_report
```

[运行报告](../reports/f23_stdio_replacement_20261203/guest.json)记录系统、SDK、
ISO、夹具和工具的摘要；[证据清单](../reports/f23_stdio_replacement_20261203/manifest.json)
同时校验原始串口记录压缩档。

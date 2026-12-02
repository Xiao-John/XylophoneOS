# f96fbded · F23 Files 会话句柄容量客体验收

在同一源码上分别构建默认系统和 `--files-handle-capacity 288` 候选。两套都保留每进程 256 个 POSIX FD、全局 1024 个 Files 打开描述与 256 个 Files inode 对象。普通原生 Xsh 使用生产 `files-resources` 核对每阶段的实际占用和容量，工作盘为 16 MiB FAT16。

| 场景 | 客体断言 |
| --- | --- |
| `clean` | 一个会话保留同一 inode 的内容 pin 并达到配置上限。首个额外 open、截断另一个文件的 open 及额外 retain 均返回 full，原输出与当前占用保持。独立进程由 Xsh 启动，打开截断目标并读回原字节。旧路径改名并替换后，现有 pin 仍读到原内容。释放一槽后用新句柄重新达到上限，最后显式关闭。 |
| `exit` | 相同满额、拒绝和复用流程后，持有全部句柄直接退出。Files 会话与对象余额恢复。 |
| `launch` | 原生 newlib `dup` 实际填满 FD 至 255，每次额外复制返回 `EMFILE`。同一进程持有 256 个 Files 句柄。默认配置下原生 loader 的打开请求返回 Files `full`。候选配置下同一程序经原生 `spawn_file_options` 启动子程序，子程序读取文件、退出并由父进程收集。父进程再次证实 FD 表仍满。 |

每项退出后核对物理页、任务、退出完成项和 Files 占用回到基线。`sync` 后从专用工作盘离线读取文件，确认原始内容。启动检查限定在原生显式 loader 调用与默认启动描述符路径，GNU `posix_spawn` 的整表继承另行处理。

```sh
python3 tests/f23_files_capacity_guest.py --system "$XOS_SYSTEM" \
  --system-source "$XOS_SOURCE_SNAPSHOT" --handles 256 --output "$XOS_DEFAULT_REPORT"
python3 tests/f23_files_capacity_guest.py --system "$XOS_FILES288_SYSTEM" \
  --system-source "$XOS_SOURCE_SNAPSHOT" --handles 288 --output "$XOS_EXPANDED_REPORT"
```

目标 GNU GCC 16.2.0 语法和 Python 3.12.15 解析已通过。实际系统、SDK、镜像、程序和工作盘输入由生成的报告与串口日志绑定。

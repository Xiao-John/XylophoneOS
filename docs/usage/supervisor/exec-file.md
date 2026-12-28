# `exec-file <path> [args]`

在 `xsh>` 从工作盘装载静态 ELF，并等待结果。先打开并保持读锁，读取有界 ELF
header/PHDR，逐段逐页读取与映射，清零 BSS；关闭源文件成功后才启动子任务。
文件在读取期间不能被写打开/替换，失败关闭并回滚所有构造资源。

文件不再受 128 KiB 启动模块上限限制；最多 65536 用户页（含栈），同样检查
入口、范围、对齐和 W^X。文件的 machine 必须与当前客体相符。
在 ARM 工作盘上，x86-64 文件会返回 `elf: rejected reason=target`。
[ARM SDK 示例](../../e04_loader_sdk.md#在-aarch64-工作盘上运行独立程序)演示了
编译、导入和冷启动。运行自己的静态程序可使用以下命令。

```text
exec-file /bin/example.elf arg
```

默认成功不刷日志，非零退出/故障/取消仍显示；trace on显示实际PID和完整结果。
前台等候可单独按Escape取消。命令按空格
分词，无引号；SDK 可处理含空格的路径，但终端暂不能表达它。
查找/检查/结构化启动诊断见[xsh](../../xsh.md)，装载机制见E08和E04文档。
普通exec-file不赋予程序构造子任务的权限；工具驱动使用exec-driver。

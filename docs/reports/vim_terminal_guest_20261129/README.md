<!-- SPDX-License-Identifier: Apache-2.0 -->
# Vim 终端交互客体验证

2026-11-29。按仓库锁定的 Vim 9.1.0000 源码归档和实验补丁，在匹配的 glibc
SDK/profile 与 ncursesw 上从干净目录重新构建 huge Vim。新系统使用工作区的
构建输入，包含其他未提交端口改动。各对象摘要和范围见
[qualification.json](qualification.json)。

QEMU 客体在新建 FAT 工作盘上通过 tty-run 进入 Vim。测试输入 `gg0iHELLO`、
Escape、`:wq`，确认屏幕显示、插入模式、写入提示、退出码 0 和备用屏幕退出。
xsh 随后成功接收帮助命令。sync 后重新启动同一盘，用新的 Vim 进程检查文件
第一行，关机后导出文件并比对完整字节。这是单个 ASCII 文件和固定 24×80
终端的资格。短写、终端 select 请求和 SIGALRM 未实现引起的问题及其修复
记录在 [工作记录](../../work_log/8d42e901_vim_glibc_v0_probe.md)。

[guest_excerpt.txt](guest_excerpt.txt) 是原始串口记录的派生摘录，省略运行期
诊断和转义序列。`terminal alternate screen exited` 表示原始记录中观察到
对应转义序列。原始日志保存在本机构建目录。补丁和两个测试入口尚未覆盖
vimrc 临时目录、正则超时边界、宽字符、异常退出、故障注入或完整终端功能矩阵。

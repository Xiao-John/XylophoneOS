# e3714b96 · F10 有界syscall轨迹

使用固定官方wechat 4.1.13.29、Ubuntu 22.04.5 ECS、Xvfb/D-Bus和全新未登录HOME。
资源峰值沿用独立无strace的 #563；本次ptrace观察不用于时延或内存容量结论。

新增mwh_linux_trace.py：最长30秒、捕获至多32 MiB，默认12秒/8 MiB。
strace -f -ttt -T -s 0记录调用、参数/flags、返回和时序，字符串payload长度为零；
路径仍保留。读取器达到时间/字节边界就停止并终止tracer进程组，外层systemd
MemoryMax=3G、TasksMax=256、RuntimeMaxSec=25、KillMode=control-group兜底清理。
日志混有应用stderr，解析器单列未匹配行；边界处可能截断一行或未完成调用。

第一次尝试把32 MiB RLIMIT_FSIZE施加到整个服务，应用继承限额后以153/SIGXFSZ
退出，记录为失败。第二次改由读取器控制trace字节，不限制应用文件，实际捕获
7286326字节，持续12秒后由工具发SIGINT终止tracer；压缩轨迹约773 KiB。

实际stderr有无PID前缀、[pid N]前缀以及文件输出的数字PID三种格式。初版汇总仅
支持最后一种，原capture_report.json的空计数不可用。保留实际capture_tool.py，
修正解析器并对同一原件重放生成summary.json；两组格式/unfinished-resumed测试通过。
不把resumed再计为一次调用；无前缀部分标作initial，不猜其后真实TID。

重放统计122种syscall、49769次已开始调用、217条非调用/未匹配行。高频包括
getpid 6692、futex 4008、openat 3795、newfstatat 3354、mprotect 3150、mmap 2923、
read 2745、gettid 2732、close 2572、pread64 2551、recvmsg 1759、poll 1279。
这些计数不是最终必须实现矩阵；需按成功路径、允许失败探测、sandbox与登录后
分支分别归因，再用于F12–F14优先级。原轨迹保留具体flags、ioctl、错误和顺序。

[原轨迹](../reports/mwh_f10_trace/trace.log.gz)、
[修正汇总](../reports/mwh_f10_trace/summary.json)、
[来源与限制](../reports/mwh_f10_trace/provenance.json)随平铺清单提交。
云助手分块导出后核对完整压缩文件SHA-256，再解压重放；原采集字段保留。
首次失败和解析器修正都单列，不以工具退出码0宣称应用成功。退出后整组服务清理。

公开路径检查为PUBLIC_READY；人工复核的/tmp路径均为ECS的X11、D-Bus与Xauthority客体路径。
逐项核对本报告平铺清单通过；全历史manifest检查仍报告既有目录格式失败，与本模块无关。

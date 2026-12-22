# F23 IPC handle profile 定向客体验收

生产源码 `7cece1fc9bf2909e059cdb42b0a6c8c948999b14`、单 CPU QEMU，
512 MiB 内存。系统 manifest 的 2587 项源码哈希在运行前后均复核。
两轮 profile 客体覆盖四类引用共享 8/16 准入、fork 默认额度、线程共享、
失败 exec 保留和成功 exec 重置，以及单进程实际持有全部 16 个 grant 后，
独立进程资源不足、释放一项后成功。每轮后物理页和进程资源基线一致。
旧 delegation 客体四个场景通过。

报告为脱敏派生版，串口及 QEMU 日志是原字节的 gzip；原始报告和编译回执
另行保留。完整多进程四类委派由宿主生产分支测试覆盖，非本 guest 的结论。
只读/COW/跨页请求、扩展 profile 的全局端点引用表压力及多核未运行。
本目录不声称 Net2 与扩容 profile 组合已验。

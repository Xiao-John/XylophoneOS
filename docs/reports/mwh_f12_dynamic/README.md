# MWH F12 动态执行：本地资格

源码 `4df14d3a3f6b97619ad19287b57904b1b1a849e9`，已整合 main `c9325641`。
系统 build `8e4f4b34a719372d`；完整系统/SDK/ELF 摘要在各 report 中。
QEMU 11.1.2 本机运行，配置固定版为11.1.3；固定版本 CI 独立记录。

单核、四核各7场景 passed_subset，每次页/任务/完成记录恢复同次启动的基线。
原始串口包括缺失 syscall 的真实 -ENOSYS；robust_list/rseq、线程、信号、桌面和微信
尚不在该片资格内。VM 动态探针只验证其明确列出的边界，不能推导完整 Linux VM。

运行入口见 [工作记录](../../work_log/c7e012ab_mwh_dynamic_loader.md)；
语义与未完成项见 [profile](../../contracts/mwh_dynamic_profile.md)。
Ubuntu 输入通过官方包摘要和 ELF 摘要双重核对，与原 ECS 采集字节相同。
本目录仅保存回执与日志；原生程序和 Linux ELF 均不作为此报告的分发物。

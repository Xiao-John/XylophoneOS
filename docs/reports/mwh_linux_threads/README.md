# MWH Linux pthread 消费者资格

基线 main `ecea4775`，最终执行源 `8377545d9c1ff50af61d644cad073cb53bd434e1`，
system/SDK build `382b412d8728337a`。Linux策略在用户态实现，使用已合入的
通用上下文/原子等待机制。实际语义与限制见[契约](../../contracts/mwh_linux_threads.md)。

| 运行 | 实际结果 | 原始证据 |
|---|---|---|
| 本地单核/四核动态组合 | 各10项，含raw clone、两次真实glibc pthread及原7项回归 | [单核](dynamic_1.json)、[四核](dynamic_4.json) |
| 生产消费者host ASan/UBSan | PRIVATE/shared隔离、robust pending解锁和owner death通过 | [日志](host_sanitizer.log) |
| 固定QEMU11.1.3 CI | 单核36项、四核29项通用回归；两组动态各10项通过 | [CI单核](ci_static_1.json)、[CI四核](ci_static_4.json)、[动态1](ci_dynamic_1.json)、[动态4](ci_dynamic_4.json) |
| CI真实Linux对照 | 同一pthread ELF、锁定loader/libc退出0，七类行为标记通过 | [结果与原输出](qualification.json) |

CI run [48096661398](https://github.com/Xiao-John/XylophoneOS/actions/runs/48096661398)
验证head `8377545d`；checkout为GitHub合成merge `5500ec2b`。本地使用QEMU11.1.2，
两处的实际工具、SDK/镜像和ELF摘要分别保留于各自报告，不能互换产物资格。
本地ISO为`466b76952ad5ab3b57ae443b08958e77c55a3613c8735945fc157f67f151c8ad`。

两次pthread用例均核对TLS/返回值、signal mask继承及隔离、实际mutex/condition
对象范围内的成功park、clear_tid地址上的真实join等待及退出wake、条件变量超时、
普通robust owner death。每个案例结束后页/任务/完成记录恢复精确基线。
raw clone另核对错误参数、TID发布、创建失败不消耗TID、相反命名空间wake为0/
混合WAIT拒绝和独立退出。
短写可能把broker诊断插到应用一行中间；runner只在行为标记读取时移除已知诊断，
park/join判据仍读取原始串口。[本地单核串口](dynamic_1.serial.txt)、
[本地四核串口](dynamic_4.serial.txt)与CI串口均逐字节保存。

三次实际失败保留：[MAP_STACK](first_1.json)、[console长度](map_stack_1.json)、
[短写标记读取](short_write_1.json)，对应串口同目录。前两次分别暴露真实映射和
输出适配问题；第三次为runner标记读取失败，未改写原结果。详细修复与命令见
[工作记录](../../work_log/7d31b6a2_mwh_linux_threads.md)。

完整license_audit在已有`tests/f25_wait_handshake_model.py`缺少SPDX处失败，
见[日志](license_audit.log)；新增官方包版权原文、摘要及SDK材料比对在此前已完成。
本组提交来源锁/配方/版权文本，不分发下载的Linux二进制。材料检查不替代逐成员审查。

证据采用[平铺清单](manifest.json)；[来源](provenance.json)记录原始运行和逐字节复制
关系，commit为完整性根。完整WeChat、异步信号/取消、进程共享与PI futex、同进程
多CPU并行及128线程压力均未由本组验收。下一模块继续F13进程与信号生命周期。

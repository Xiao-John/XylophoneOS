# F13-A前置：逐线程请求存储回归

此片仅将陷入请求迁入线程对象，未启用多线程准入或F13 op11–15。
Host直接运行生产execution_request的两请求独立状态检查，ASan/UBSan通过。
回归实际运行F11单核完整组（含100周期）、四核integration、F12动态1/4CPU。
各次源码/SDK/镜像和场景状态见qualification.json；同一build的文档/CI提交不会改绑源码。
本地QEMU11.1.2，固定11.1.3另由PR CI运行。

四核动态第一次实际退出0，但reclaimed记录插入MWH_TARGET_OUTCOME，测试标failed。
测试只去除严格匹配的完整reclaimed记录后检查全部真实状态，保留原始串口并重新运行。
两项扩大host回归被已有夹具过期阻止，具体首个阻塞也保留在qualification中。
这些不表示对应模块资格通过。工作记录见
[交接](../../work_log/1bf4e809_mwh_context_request_slots.md)。

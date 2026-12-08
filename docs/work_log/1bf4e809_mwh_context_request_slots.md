# F13-A 前置：逐线程陷入请求存储

范围：执行域内部结构调整，不启用新公共操作或多上下文feature。
绑定只保留主体、镜像代次、策略和确认状态；token、deadline、copy累计额度与
trapped/delivered转为线程生命周期内预留的execution_request。

trap、receive、copy、FS设置、complete均从具体线程请求取得身份，receive按未交付
最早token选择；已交付请求保持独立。超时逐线程观察，原单线程超时仍终止目标。
单线程bind限制继续生效，F13 op11–15暂不实现，不能据本组宣称多线程已可用。

host请求状态测试覆盖两个同binding请求的独立token/deadline/copy/delivery、
重复capture拒绝、恢复只重置当前请求、deadline溢出与全局token耗尽。
原生构建通过（首轮未提交快照build3ec5fe2724aa6f70，后续以冻结快照重新构建）。
task_capacity_host扩展检查停在已有pager相关stub缺失的编译错误；未将其报告通过。

后续：新冻结镜像运行F11完整组和四核integration，以及F12动态1/4CPU，核对资源回收；
随后再实现上下文prepare/start/abort/finish和多线程准入。外置构建目录复用一份，
源码工作树约46MiB，无容器。

## 冻结回归结果

F11完整单核13项（含100周期与未绑定拒绝）、四核integration9项，F12动态单核7项，
四核重跑7项均passed_subset。逐请求host状态检查及ASan/UBSan通过。
四核动态第一次退出0但任务回收日志插入结果诊断，测试状态为failed；修正为只移除
严格匹配的完整reclaimed记录后核对真实结果，重新构建并重跑四核动态通过。
各组build/commit/ISO/SDK身份分别保留在docs/reports/mwh_context_slots/qualification.json，
避免把后续文档/CI提交冒充早先运行的源码身份。单线程公共准入保持。

额外ipc_v1_grant_reference_host停止在已有源码抽取签名不存在处，未进入编译；
原task_capacity_host停止在pager相关stub缺失。两项不作为本组通过证据。
下一实现直接从本PR主线开始，按已合并#629契约为同一目标创建第二个实际上下文，
为独立事件添加prepare/start/abort/finish，继续受控clone/TLS与futex纵切。

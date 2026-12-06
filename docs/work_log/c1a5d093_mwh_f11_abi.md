# c1a5d093 · F11 ABI布局细化

冻结96字节请求、64字节query输出、128字节陷入事件与0..6操作、错误值、
全部未用字段零规则、主体权限、单次token、copy/timeout预算和退出语义。
sys128保持claimed；此PR不引入可调用常量、dispatch或SDK能力。

源码审计覆盖INT80分发、thread kernel_rsp、process_start准入、finish_task、
exec/fork和用户copyout。SYSCALL尚无入口；需独立装配完整IRET帧、可信栈与入口隔离。
目标先限定单线程和已驻留低地址映射，后续多线程/异步供页扩展单独验收。

在基线762a21e0构建普通系统c6ef263010f5aa7c，静态原生INT80探针对未知sys128
实测返回-2并以0退出。新ABI查询失败应拒绝启用，不把旧invalid当作Linux errno。
结构offset/size静态断言由目标G++编译验证。新执行域运行未实现。

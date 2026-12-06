# a61fc903 · F11 执行域认领

范围为sys128通用执行域的用途认领与设计契约。首片限定单线程Linux目标和独立
代理，明确全部调用入口准入、一次性token、copy预算、失败原子性和退出撤销。
状态claimed；操作布局尚待细化，不产生可调用ABI，不声称Linux程序已执行。
已阅读内核/装载器/工具链与现有IPC契约，检索主线无sys128定义。
验证为文档差异检查；实现、宿主ABI检查及真实客体均未运行。
下一步：入口与任务生命周期源码审计，确定布局和错误数值，再独立PR实施。

登记复核：sys128所在号段为reserved，逐项认领为claimed；使用主线
`tests/docs_consistency.py::check_registry` 对本分支完整syscall头集合核对通过
（79个已分配syscall），未生成新常量。

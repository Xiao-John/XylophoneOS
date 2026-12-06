# F28 holder-authenticated grant reference observation

2026-12-06。Net2 readiness 的旧 readonly holder 可以跨断线保留页；若服务在
断线时仅释放自己并立即归还树额度，就会把仍存活的 grant 留到全局池。全局 close
会撤销 libc 正在读的映射，也不能代替安全退役。本模块只补通用内核观察缺口，
网络保留队列及策略独立交付。

## 机制与 C20 登记

- 已核查现有 query：action27 是 bootstrap supervisor 的全局池快照，不能证明
  某个 grant 的最后外部 holder 已退出；action24 没有输出，action23 是全局撤销。
- 分配空闲 sys88 action31 `grant_reference_snapshot`。固定40字节 version1：
  header16、handle8、holders4、mappings4、reserved8；arg3 与输入计数/保留域为零。
- 只接受当前调用者真实持有的 grant handle，readonly 权限足够。统计该对象所有
  存活 handle 与 mapping 记录，包含自身；重复 handle 不按 PID 去重。不暴露
  其他进程身份/映射地址/内容，不授予 manage，不创建引用，也不改 owner/budget。
- 同步共享 ABI、原生 SDK、manifest、ABI registry、grant 契约与 SDK overview。
  SDK `ipc_v1::query_grant_references(handle, output)` 失败保留 output；旧内核
  unsupported，不添加 feature bit/query flag，也不重写其他接口。
- 服务须先停止自身新 delegation，保留 owner 引用/映射/原树 charge；仅观察到
  自身最后引用和自身预期映射，再尝试 local-release。任何 query/release 失败
  继续保留 charge。这个快照不承诺阻止后续 delegation。

## 定向验证

```sh
python3 tests/ipc_v1_grant_reference_host.py --output "$XOS_GRANT_REFERENCE_EVIDENCE"
```

GCC14.2、ASan/UBSan **PASS**，三组实际生命周期行为。fixture 原样提取生产
snapshot、sys88 flags/dispatch、preflight、mapping removal、holder release 与
global destroy；仅页表/物理引用边界及 user copy 使用 host seam。真实 VMA/
thread pin 实现参与检查，不以另一套引用模型代替生产计数和清理。

1. readonly owner/peer 查询全对象计数、同 PID 多引用、无关对象排除；foreign/
   stale/zero token、版本/形状/保留域/flags、读写地址和 closing 拒绝不写输出。
2. 对端 pin 阻止实际 release，引用/映射和原预算归属完整保留；解除 pin 后
   对端 local-release 变为 owner 1/1，最后 release 销毁底页；槽复用仍拒绝旧 token。
3. owner 先释放保留 readonly peer；peer 最后释放回收底页；合法 manage close
   同时退役所有 handle/mapping，此后观察旧 handle 拒绝。

`git diff --check` **PASS**。host 报告及临时编译输入在源码树外，记录实际生产
源码 SHA。该 fixture 不执行 guest，也不声称覆盖整个进程退出调度路径。

## 阶段衔接

当前模块 guest **not_run**。主线同源组合镜像已纳入生产变更；F28 服务单独绑定
retiring pool 与完整认证树域，用实际旧客户端保留/耗尽/释放恢复闭环补客体证据。
查询不能用 global pool 数量猜测，不能用忙碌时丢弃 charge 或全局 revoke 兜底。
本 PR 不依赖 PCM、图形或 peer-budget 的其他在途实现。

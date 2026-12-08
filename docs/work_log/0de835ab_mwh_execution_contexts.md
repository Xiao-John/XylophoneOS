# F13-A 受控执行上下文实现

基线 a8cc885e；本组主 agent 独立负责 execution_domain ABI/SDK、通用请求状态、
x86受控上下文构造/生命周期和 tests/fixtures/mwh 的对应客体。复用现有稀疏树，
构建外置且串行。当前三棵已登记工作树，不新增工作树、不触碰其他审查分支。

按已合并 #629 契约实现 op11–15 和显式多上下文bind，建立真实1:1执行上下文。
当前调度器按进程group选单CPU运行；四核只证明跨CPU代理往返和group迁移，
不宣称同一进程多个线程同时在不同CPU执行。后者仍属F24后续基础工作。
Linux clone/futex/信号策略留用户态，本组先闭合通用上下文的真实双线程往返。

## 实现

sys128 op11独立输出96字节v2查询，旧64字节query的features1/3保持；新bind显式
选择1..128额度。op12先校验源token及40字节seed，预留真实thread_record/内核栈、
FPU/逐线程请求槽；复制源现场后替换RSP/FS/RAX。op13复查入口/栈/TLS再发布ready，
op14只回滚未启动线程。源token完成自动回滚剩余预留，旧TID不复用。

op15只结束指定token所属线程，主线程先退出仍保留身份锚，最后活线程发布一次真实
进程终态。工作线程借用Linux页，不经原生reaper释放用户栈/TLS。整组退出、撤销、
controller/broker死亡与超时沿既有全组停止/回收路径，先停上下文再释放地址空间。
请求shape、镜像代次、broker身份、源token/TID与额度继续严格检查。

共享头/SDK及manifest、架构机制、原生reaper与客体改动形成同一个交付闭环。
ABI登记与e04同步；Linux号码/clone标志/线程库策略继续由用户态解释。

## 实际验证

最终执行源 `7ddbd9e3`，整合 main `6abe8c7f` 后重新构建。单一外置系统build
`7cbdbffa1d691357`；公开完整场景、源码/SDK/工具/ELF/ISO摘要和串口见
[回执](../reports/mwh_execution_contexts/README.md)。文档提交不改变其执行源。

```sh
python3 scripts/build.py --output-dir "$MWH_SYSTEM"
python3 tests/mwh_execution_domain_guest.py --system "$MWH_SYSTEM" --output "$MWH_STATIC_1" --cpus 1
python3 tests/mwh_execution_domain_guest.py --system "$MWH_SYSTEM" --output "$MWH_STATIC_4" --cpus 4 --integration
python3 tests/mwh_dynamic_guest.py --system "$MWH_SYSTEM" --inputs "$MWH_INPUTS" --output "$MWH_DYNAMIC_1" --cpus 1
python3 tests/mwh_dynamic_guest.py --system "$MWH_SYSTEM" --inputs "$MWH_INPUTS" --output "$MWH_DYNAMIC_4" --cpus 4
```

四组串行全部通过：static1=23项、static4=18项、dynamic1/4各7项。两组100轮分别
逐轮验证资源；各场景结束后free pages/tasks/completions精确回到各自基线。
4CPU实际陷入来自0/2/3，观察到3→0、3→2及0→3恢复。局部stack保护变更验证
start再次核验映射；未覆盖任意活线程VM更新与并发终止的完整竞争矩阵。

生产execution_request及wire布局host用`c++ -std=c++20 -Wall -Wextra -Werror
-fsanitize=address,undefined -Isrc/shared/include tests/mwh_execution_domain_table_test.cpp`
编译并执行通过。新撤销用例首次因测试携带多余token被shape拒绝；失败及修正后
重新构建的结果各自保存。更早`88fa11cc`单核生命周期20项也通过，其证据未改绑最终源。
本地QEMU11.1.2；PR的固定11.1.3 CI独立检查最终提交。

本树约46MiB、单个外置构建约88MiB；未创建容器。接续时共发现4棵登记工作树，
本线复用已有MWH树；另两棵审查树保留，未再创建树，也未清除其他分支文件。

## 边界和下一步

128是准入上限，尚无128活线程压力资格；真实物理分配失败注入未运行。当前调度器
仍为同进程group单CPU执行，4CPU回执只证明独立进程跨核与group迁移。完整同进程
SMP属于F24后续。旧profile动态程序回归通过不能推出Linux pthread或微信通过。

下一独立模块F13-B：先认领通用原子compare/park/wake及完成通知契约，明确无限等待
与当前陷入watchdog分离、取消/超时与解除映射的身份；随后实现用户态clone、
clear_child_tid、robust退出及未修改glibc pthread。禁止用无限yield轮询或假成功
替代等待；信号/fork/exec继续独立交付。MWH完整初版目标保持进行中。

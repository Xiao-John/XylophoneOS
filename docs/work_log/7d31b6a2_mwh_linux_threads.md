# MWH F13：Linux 线程消费者

状态：passed_subset，交付PR #636。基线为 main `ecea4775`（#635）。本组接续工作区已有的
Linux clone/futex/robust-list 实现和锁定 pthread 夹具，交付实际 1:1 Linux
线程、TLS、互斥/条件变量、join 与普通 robust owner-death 的限定资格。

## 协作范围

- 主 agent：接续 `src/user/mwh/{broker,launcher,linux_threads}.*`、构建接入、
  契约及本工作记录；独占全部构建和客体运行。
- 线程审查 agent：审查已有内核契约，按已认领范围修订 `linux_threads.*` 与
  `tests/mwh_linux_threads_host.py`；主 agent 复核实现并统一构建验收。
- 夹具审查 agent：审查锁定输入配方与 Linux 对照，按已认领范围修订
  `tests/fixtures/mwh/` 和 `tests/mwh_dynamic_guest.py`；主 agent 复核测试判据。
- 最终证据审查 agent：只读核对报告、原件复制及资格结论，运行证据索引检查。

共享 `docs/state.md` 由合并者在里程碑更新。本组过程与结果写在此记录。
源码、测试和配置在绑定构建/客体阶段冻结；所有原有工作区改动按原来源接续。

## 验收与交接

最终执行源 `8377545d9c1ff50af61d644cad073cb53bd434e1`，system/SDK build
`382b412d8728337a`。本地Python3.12.15、GCC16.2.0、Binutils2.47.20260726、
QEMU11.1.2；CI使用固定QEMU11.1.3。输入与实际产物身份见
[报告](../reports/mwh_linux_threads/README.md)。本组不增加公共内核ABI，依赖
已实现的sys128 op11–20；原生GNU pthread资格保留各自绑定。

```sh
python3 scripts/build.py --output-dir "$MWH_SYSTEM"
python3 tests/mwh_dynamic_guest.py --system "$MWH_SYSTEM" --inputs "$MWH_INPUTS" --thread-inputs "$MWH_THREAD_INPUTS" --output "$MWH_THREAD_1" --cpus 1
python3 tests/mwh_dynamic_guest.py --system "$MWH_SYSTEM" --inputs "$MWH_INPUTS" --thread-inputs "$MWH_THREAD_INPUTS" --output "$MWH_THREAD_4" --cpus 4
python3 tests/mwh_linux_threads_host.py --sanitize
python3 tests/abi_doc_consistency.py
python3 scripts/license_audit.py --build "$MWH_SYSTEM"
```

单核/四核各10项通过，包含两次实际glibc pthread。mutex、condition和join均要求
内核成功park，join地址须与真实clear_tid相交；pthread各四次退出wake为1。
每个案例结束后free pages/tasks/completions精确恢复，本地单核基线`129329/3/1`，
四核基线`129328/3/1`。
生产消费者ASan/UBSan及ABI文档核对通过。完整license_audit停在主线已有的
`tests/f25_wait_handshake_model.py`缺少SPDX；新增来源/版权材料与SDK比对在此前完成。

CI [48096661398](https://github.com/Xiao-John/XylophoneOS/actions/runs/48096661398)
在head `8377545d`（合成checkout `5500ec2b`）通过36/29项通用单核/四核回归，
以及各10项动态组合。相同pthread ELF在锁定Linux loader/libc下也退出0，全部行为
标记通过。官方包来源/成员摘要、编译器/链接器/依赖与最终ELF均由实际receipt绑定。
旧CI因后续源修正被取消，不能混为通过。合并前检查以最终PR head为准。

本组复用原稀疏工作树和一个外置系统构建，构建串行；来源锁定的准备输入已逐文件
重新核对，官方包版权由匹配归档提取。新增代码Apache-2.0，原包各自条款与声明保留。
分支工作区原有线程代码按既有来源接续，其余工作树状态保留。
平铺证据索引与暂存公开路径检查通过。原始串口的CRLF及末尾提示符空格逐字节保留；
提交空白检查覆盖其余文本，原始串口通过清单摘要验证。

## 当前边界与下一步

Linux线程消费者具备1:1上下文、clone/TLS/TID事务、私有驻留字等待、正常线程返回/
join、普通robust清理及信号掩码状态。当前每VA只准一种活动PRIVATE/shared等待空间，
冲突WAIT明确EOPNOTSUPP；相反空间WAKE为0，活动声明到线程下一次陷入才退休。
同进程仍按group单CPU调度，128是准入额度，没有128线程/WeChat容量资格。

下一独立模块F13进程与信号：先冻结受控fork/exec/wait与信号递送/异常帧/取消的
生命周期及权限，再实现用户态Linux策略和实际消费者；F14文件描述/Unix IPC与
F15桌面、网络、持久化继续各自阶段。该线程切片不关闭完整MWH初版目标。

## 已保留的实际失败

- `2188ded0` / build `fec654da17205acf`：true、动态VM、raw clone 通过；
  pthread_create 在栈 mmap 返回 EINVAL。随后接受 Linux x86-64 的 MAP_STACK
  无额外行为提示；下一次实际 flags=131106（MAP_PRIVATE|ANONYMOUS|STACK）成功。
- `15037a33` / build `e74858970bcb85ae`：pthread目标实际退出0，串口已证明mutex/
  condition/join成功park和clear_tid唤醒；最终缓冲write被原生console256字节上限
  拒绝，因此缺少行为标记，runner如实失败。本轮为write/writev返回真实短写以恢复
  glibc重试。失败报告与串口在最终报告目录保留，不能记为完整通过。
- `27ef5a77` / build `2580bd1810b300b8`：目标退出0，缓冲输出真实分为256/36字节，
  broker诊断插入两个短写之间，拆开一行标记。runner因原始连续串匹配失败；现仅在
  标记读取时去掉已知broker诊断并重组应用文本，所有park/clear_tid证据仍读取原始
  串口。原始失败保留，重组验证本身不改写为一次客体通过。

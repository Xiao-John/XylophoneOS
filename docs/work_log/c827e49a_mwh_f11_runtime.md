# c827e49a · F11 陷入—代理—恢复

范围：实现已由 #556 冻结的sys128 v1、x86-64 SYSCALL入口、原生SDK查询/调用与
受控静态Linux ELF测试。内核保存现场、限定复制和恢复；Linux号码/errno由用户态
测试broker解释，ELF仍使用已有用户态装载器。

固定单CPU/单线程profile：16绑定、每代理8绑定、一次复制4096 bytes、每token累计
64 KiB、每次陷入最多30秒。生命周期接入start/finish/reap和单调到期；代理或控制者
退出终止目标，building撤销释放未发布完成记录。确认后才可start；绑定后冻结
创建/PIO授权，控制者和代理暂不允许fork/exec/线程开启。低用户窗口驻留页为首片范围。
共享头布局96/64/128 bytes，SDK manifest列真实布局和额度，资格由固定产物回执给出。

原型首轮copy曾把物理地址直接当内核虚拟地址，在CR2约0x6db032处fault；修为
physical_pointer映射后往返通过。生命周期审查又发现building撤销留下未发布completion，
已在domain_finish清理，并在控制者仍活着时验证回收。两次失败/修复不冒充首次通过。

验证入口：

```
python3 scripts/build.py --output-dir build/mwh_runtime
python3 tests/mwh_execution_domain_guest.py --system build/mwh_runtime --output "$XOS_F11_OUTPUT"
c++ -std=c++17 -I src/shared/include tests/mwh_execution_domain_table_test.cpp -o "$XOS_F11_TABLE_TEST"
```

客体runner从导出的SDK编译，构建前后核对system/source/SDK/ISO及探针哈希。覆盖write
返回长度、unknown -ENOSYS、跨页双向copy与失败不写、只读/坏地址、重复receive/complete、
外部确认、原生INT80绕过、坏栈、未绑定SYSCALL、超时、控制者/代理退出、building撤销、
每代理8绑定/第9个拒绝、另一代理前进，以及100轮创建退出。每组回到free-pages/tasks/
completions基线。host表检查系统16槽/耗尽/重用和序号不回绕；AArch64仅通用头编译检查。
实际绑定结构104 bytes、表1680 bytes，另有4096字节缓冲与有界user_copyout预检对象。

最终构建和Linux对照回执另随平铺报告交付。完整COW/共享别名/pager组合、真实动态ELF、
4MiB低地址Linux布局、TLS/clone/exec/信号、SMP与微信未运行。下一步由F12–F14把F10轨迹
归因到装载器、进程/内存与文件/socket代理契约；不得把该静态切片写作微信已可运行。

最终提交8eb149d0构建137476b92af370c9通过12组客体，基线129464页/3任务/1完成记录，
每组精确恢复，含100轮和另一代理在满额绑定下前进。Linux对照三个相同哈希ELF退出0。
[固定回执](../reports/mwh_f11_runtime/README.md)保留源码/SDK/ISO/工具/ELF绑定与串口。
内核符号实测固定机制内存共7384字节（表1680、缓冲4096、copyout1592、入口指针16）。
ECS采集后测试用户无进程，系统盘4476 MiB已用、33622 MiB可用；旧失败服务保留诊断状态。

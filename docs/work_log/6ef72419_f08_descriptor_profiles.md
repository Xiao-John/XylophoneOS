# F08 显式 FD 配置与完整运行库容量

## 变更

系统、native/threading SDK、static glibc SDK新增`--descriptor-capacity`，允许32–512
且为32倍数，默认256。生成并导出同一resource_profile.h，kernel/Files/两套libc
使用一致值，512配置同步提高inode/FatFs锁到512。策略纳入构建身份和实际manifest。
GNU shared runtime依据输入C SDK策略选择，terminal私有overlay保留安装配置。
glibc generic sysconf仅新增_SC_OPEN_MAX到实际getdtablesize，保留其它行为，
取消“总失败stub”标记；getrlimit与getdtablesize继续实际表上限，未增加setrlimit。

## 实际验收

冻结生产提交`fba5c6f5`的完整ordinary系统build `ddafad59a7459211`和新static glibc
SDK通过：native/glibc各两次508不同文件、FD511、CLOEXEC/offset共享、EMFILE前
拒绝O_TRUNC、关闭复用和重复资源恢复。三项glibc公开查询及native sysconf都返回
512。六个离线文件样本匹配。默认256和显式512宿主回归均通过，glibc512包含
ASan/UBSan；32/256/512公开limits实现编译与失败输出检查通过。

[公开证据、保留失败与重现入口](../reports/f08_descriptor_capacity_20261129/README.md)
明确区分宿主与QEMU、早期夹具/工具依赖失败与最终结果。原始manifest/report摘要
和产物身份不改写。第一份GNU SDK未用于成功guest，最终SDK重新从锁定来源完整构建。

F07/F06合并后的混合FD/VMA/thread profile需使用另一个源身份的组合验收；本次
不转移资格。默认旧profile保持，独立pipe/socket/进程预算未扩大。硬件/SMP及
完整动态GNU组合不由此结果推导。

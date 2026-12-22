# MWH 活上下文 VM 单页资格

基线 main `0e064361`；最终执行源 `0d004594a1a8f7ee7ac25ab94a6a4d5bf44e16b7`，
系统/SDK build `d9ff7fedf5afd696`。本地 GCC16.2.0、Binutils2.47.20260726、
QEMU11.1.2；PR CI另用锁定QEMU11.1.3，结果由其具体head检查记录裁定。

## 真实对照与通过范围

| 运行 | 结果 | 证据 |
|---|---|---|
| 旧准入四核定向 | failed：心跳后首次map返回-7 | [报告](negative_4.json) · [原始串口](negative_4.serial.txt) |
| 最终四核定向 | passed_subset，4项 | [报告](targeted_4.json) · [原始串口](targeted_4.serial.txt) |
| 最终单核完整 | passed_subset，36项 | [报告](static_1.json) · [原始串口](static_1.serial.txt) |
| 最终四核integration | passed_subset，29项 | [报告](static_4.json) · [原始串口](static_4.serial.txt) |
| 最终动态单核/四核 | 各7项 | [单核](dynamic_1.json) · [四核](dynamic_4.json) |
| 生产paging/allocator host | 普通及UBSan各9组 | [普通](host.log) · [UBSan](host_ubsan.log) |

正常live_vm场景父上下文在首次恢复后仅运行用户指令，递增心跳并按命令实际读写
探针页；第二上下文保持delivered token。42次页操作前后都要求心跳继续前进，
包含R/RW/NONE/RX、已缓存写翻译后的权限收回、解除/同址重映射和16轮独立PT
重建/回收。四核定向及integration报告各记录42次正常路径远端owner成功更新。
owner来自操作时受gate保护的scheduler当前process，不能用保存的wait owner推定。

三个独立故障场景在R写入、NONE读取、解除后读取时，核对真实vector14、
CR2=0x52000000与faulted终态。每个完成场景均回到free pages/tasks/completions
精确基线。完整单核保留原三组100轮、35秒park及独立实例推进；四核integration
明确省略容量/100轮矩阵。`--case`选择器在报告中列出被省略的默认案例。

负控执行源为`66e04bc8ed8bc7af3e6b5b79bc5aeb7f5dca85eb`，build
`13d1c675aef4c5e9`；第一条远端map的-7是实际记录值。此后修正了fixture中
command9写分派，该位置位于负控失败点之后。原负控源码/报告保持其身份。

Host直接使用生产paging/allocator，替换CR3、TLB、CPUID容量及物理/宿主指针
边界。8个应答边界核对leaf未发布新权限且backing保留，失败后原权限/输出/计数
保留，ACK重试可回收。原生arm64首次编译因x86 CPUID及缺少MAP_FIXED_NOREPLACE
失败；后续非固定低地址hint被宿主重定位到模拟物理上限之外。最终使用独立宿主
缓冲区与模拟物理地址转换，普通和UBSan均通过。上述设置失败不算运行时内核失败。

## 证据与限制

报告、串口和host日志逐字节复制；[来源索引](provenance.json)记录原件摘要。
[平铺清单](manifest.json)覆盖所有发布叶子，commit为完整性信任根。动态串口见
[单核](dynamic_1.serial.txt)及[四核](dynamic_4.serial.txt)。

本片新增远端消费者限定独占image页。原生COW/copyout和多页续体保持owner本地
租约；远端COW未来还须处理临时nonpresent写故障与最终COW叶的重试。Host应答失败
注入覆盖算法回滚；未新增真实客体CPU不响应注入、物理耗尽或共享pager组合。
同进程线程仍按group单CPU执行。Linux clone/futex/robust、信号及微信交互继续
后续模块；这些通用VM结果不等于完整MWH初版或微信已运行。

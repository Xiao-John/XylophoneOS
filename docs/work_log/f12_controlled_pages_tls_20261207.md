# F12 controlled execution-domain pages and TLS

基于 #610 合并后的 main 实现 sys128 operations 7–10，保留 96/64/128-byte wire layouts 和 operations 0–6。

- operation 7：为暂停目标建立单页 image 映射，零填、可选最多 4096-byte 初始内容，按目标与祖先页预算计费。
- operation 8：修改单页权限，接受 NONE/R/RW/RX，拒绝 W+X。
- operation 9：移除单页并归还物理页及页表资源。
- operation 10：设置目标主线程 FS thread pointer；调度恢复目标时通过现有 per-thread thread_pointer 加载。
- query flags=1 显式发现 features bit 1；flags=0 与原 SDK available() 行为保持不变。
- 受控页操作仅允许当前 broker、binding/image generation 和 delivered token；地址限于契约规定的 image window。

所有页变更复用现有 VM 映射、保护、移除、预算和 SMP TLB rendezvous 原语。增加 host ABI 枚举/发现常量断言。

未完成资格声明：本轮未运行锁定 GCC/Binutils/NASM/QEMU 工具链构建，也未运行动态 Linux ld-linux/libc 客体；不能宣称动态程序已通过。

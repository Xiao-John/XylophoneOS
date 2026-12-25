# c8caf44b AArch64 virt 内核与原生用户态

2026-12-25，接续 84a194e1。[计划](../plans/aarch64.md) A1 将内核映射移至 TTBR1，
释放原来与 virt RAM 冲突的用户地址。架构目录实现异常帧、转换表、TLB、指令缓存同步
和私有页写故障处理。共享分配器、页引用、VM 和 COW 自检由两种后端使用。
详见[启动契约](../architecture_and_boot.md)和[原生接口登记](../contracts/abi_registry.md)。

```sh
python3 scripts/build_aarch64.py --build-dir build/arm_port/aarch64
python3 tests/aarch64_boot_smoke.py --build-dir build/arm_port/aarch64
```

Clang 23.1.8、LLD 23.1.1、QEMU 11.1.2 TCG、virt-10.0、Cortex-A57、
单核 512 MiB。c8cbc664aceb3647 通过三客体。正常镜像实际捕获只读写入、NX 取指和
保护页写入，完成分配、引用、回收及共享 VM 和 COW 页表自检。错 machine 在固件
拒绝，单字节数据损坏在共享入口拒绝。4 GiB 以上页因内存规格跳过。
见[产物和条件](../reports/aarch64_a1_boot/boot_smoke.json)、
[串口文本](../reports/aarch64_a1_boot/boot_smoke_serial.json)。下一步接入 EL0、
定时抢占和现有进程机制。

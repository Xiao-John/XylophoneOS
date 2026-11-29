# 0dc058db F09 固件 Virtio 两阶段接管与首次 DMA 门禁

## 真实失败与范围

最终 Virtio guest 首次启动中 Files 报 `bootstrap-stat=-7`，进入 maintenance recovery；
同源 ATA 路径已通过。只读 PCI 诊断确认 `1af4:1042` 的 PCI command 为 `0x0107`
（固件留下 BME），device_status 为 `0x0f`。原普通 inspect 的 BME busy 门禁使 Files
在用户驱动 reset 之前即无法取得 grant。这项真实 guest 失败保留，不改写为通过。

此次修复限定封存初始 Files 的 BOOTSTRAP_CLAIM，沿用既有 sys112 operation 12、
固定 QUERY | MMIO | DMA、单 owner 与 generation；没有新 wire ABI。
普通 GRANT 的 BME/MSI/MSI-X 拒绝规则不放松，用户态仍独占 Virtio reset、特性、
队列和块请求协议。

## 改动与失败边界

- `device_tasks.inc` 为 bootstrap backend 选择独立 inspect 回调；store 的主体、
  已有 owner、容量检查在任何 PCI 修改之前。重复认领不暂停已活跃设备。
- `pci.cpp` 仅对合法块 ID 和原本关闭的 MSI/MSI-X 接管。在首次硬件写入前预留
  pending observer，随后 mask INTx、清 BME 并读回；检查/映射失败保留 tombstone。
- 第一次 DMA 启用要求真实 status=0，且 BME/MEM enable 读回成功；status=15/11、
  缺失 observer、失败读回不放行。仅在上述成功后解除 pending。
- 关闭未完成 reset 的 bootstrap、disable 读回失败或 observer unmap 失败时保留
  占用记录。普通 MMIO-only grant 也不能覆盖，避免关闭后再授权绕过 reset。
- 用户驱动配套将 DMA 申请放在 reset 成功之后、首次 ACKNOWLEDGE/status/feature
  初始化之前。固件原 queue/buffer 从不通过这个路径释放。

## memory_init 时序与实测 profile

`memory_init` 早于 Files；只有规范化 type 1 RAM 的可用部分进入分配器，固件 type 2
不因这次交接而回收。诊断原件 `build/foundation_virtio_queue_diagnostic/pci.json`
在 Files 前后均显示 queue 0：size=256、enabled=1、status=15，avail/used index 均为 0。
desc 为 `0x1ffdd000`（4096 字节），avail 为 `0x1ffde000`（518 字节），used 为
`0x1ffdf000`（2054 字节）；256 项 descriptor 的 address/length/flags 均为 0。
这些范围完整位于 E820 type 2 `[0x1ffdd000, 0x20000000)`；type 1 上界恰为
`0x1ffdd000`，因此本次 QEMU/SeaBIOS profile 未出现 allocator 重用旧 queue 的窗口。

这一实测不证明任意固件的早期 DMA 已退役。若活跃 queue/buffer 位于可分配 RAM，
仍需分配器启用前的隔离或保留证明；Files 的晚期接管不覆盖该情况。
reset=0 的停止语义依据
[Virtio 1.2 §2.4.1/§2.4.2](https://docs.oasis-open.org/virtio/virtio/v1.2/virtio-v1.2.html)。

## 宿主验证与待执行项

可重复入口：

```sh
python3 tests/pci_observer_host.py
python3 tests/virtio_block_host.py --sanitize
```

PCI fixture 编译实际 `pci.cpp` 和实际 grant store，仅替换 PIO/页表硬件边界。
本次普通和 ASan/UBSan（关闭 LeakSanitizer）均通过 10 个 marker：既有 observer 生命周期，以及 pending
reset、封存 owner、MSI 拒绝、首次启用读回、未 reset 的 CLOSE、map 失败 tombstone、
暂停 BME 读回失败、INTx 读回失败和 disable 读回失败。失败后故意保留的记录以宿主
子进程隔离测试，未增加用于清空生产状态的接口。

初次 sanitizer 尝试因宿主 ptrace 环境使 LeakSanitizer fatal，失败报告及完整日志保留于
`build/foundation_pci_handoff_host/`；该目录的 ordinary 日志独立通过。没有改动 binary
或 fixture，以 `ASAN_OPTIONS=detect_leaks=0:abort_on_error=1` 和
`UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` 重跑同一 binary 后全部通过，回执位于
`build/foundation_pci_handoff_host_noleak/`。此次 LeakSanitizer 未执行，不声称通过。
根 manifest 绑定源文件、编译器、同一 binary 和原失败回执。
用户驱动模型的普通和 sanitizer 回执由集成方保留于
`build/foundation_virtio_handoff_final_host/` 和相应 `_sanitize` 目录，包含实际初始
status=15/queue enabled、DMA 只能在 status=0 时申请以及 initial reset refusal。

集成方在修复提交上已运行真实 modern/transitional-modern guest；两者分别通过写入、
冷启动回读及宿主离线 8193 字节逐字节核对，普通进程的启动设备认领均被拒绝。
随后默认 ATA 构建暴露新 bootstrap 回调没有随使用点一起受配置宏保护，触发
`-Werror=unused-function`。定义已置于相同 `XOS_BLOCK_VIRTIO_INSTANCE` 条件内，
保留原失败构建日志，并以新源码身份重建完整组合；旧 Virtio 通过结果不改绑。
最终组合资格以 [整合记录](4fa47c5e_foundation_integration_acceptance.md) 为准。

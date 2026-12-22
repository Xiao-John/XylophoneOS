# b70e6d34：组合源码的三种块设备后端客体回归

对冻结源码 `259b4b962ba48e509e72332fe1e74bb4520ec1c8` 的两个既有新构建系统
执行联合回归，未修改生产源码、测试脚本、暂存区或 HEAD，也未重建或混用 SDK。
ATA build 为 `946b7bec8a279878`；Virtio build 为 `755696607e880f6b`，封存
PCI instance 49。两者都采用 FD512 / anonymous VMA512 / other VMA1024，
`vm1_probe=false`，使用各自系统配套的 native SDK 编译真实 fixture。

`virtio_block_guest.py --partitioned` 三种 backend 全部通过：ATA 3 项、modern
Virtio 5 项、transitional-modern 5 项，共 13 项及 8 次独立 QEMU 启动。首个
MBR 分区起点为 LBA2048；真实 Files 写入/sync 的 8,193 字节经全新 QEMU 冷
启动和离线导出逐字节一致。两种 Virtio 另做只读启动，拒绝 Files 写入、完成真实
FLUSH，且全盘摘要不变。每阶段验证普通进程不能取得 Files 的封存设备权利。

运行前后，两个系统均完整匹配 2,524 个源码条目和 328 个系统/SDK 产物条目；
原始三份 runner 清单共 33 个文件也全部匹配。QEMU 11.1.3 / TCG /
`pc-i440fx-10.0` / 单 CPU / 512 MiB；Virtio case 没有附加 ATA 工作盘。
本组无失败项，原始报告、串口、QEMU 日志、runner 输出及实际读回字节完整保留。

配置、可重现构建和运行命令、原始输入绑定与 flat 清单见
[新公开证据](../reports/foundation_block_combined_20261129/README.md)。报告自身已使用
runner 的 portable command recipe；导出仅加 backend 文件名前缀，内容不改写。
原 build-time `not_run` 字段保持原样，后续真实运行由独立报告陈述。

未验实际云实例、物理硬件、掉电原子性、NVMe、legacy Virtio I/O transport、
不受信 DMA 隔离、热插拔、在线 resize、SMP 和长期压力；ATA 不借用 Virtio 的
RO 资格。本组不新增 host-driver 或 GNU libc 资格。下一步由整合负责者将此回执
与同一源码的内存、VMA、FD、线程及引导证据一起审阅和公开，保留各自系统身份。

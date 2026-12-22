# 6c47d1a2：组合源码的 VM2 / VM3 客体回归

本组只对冻结组合源码 `259b4b962ba48e509e72332fe1e74bb4520ec1c8` 新构建的
默认 VM 探针系统验收，未修改生产源码或既有 runner。系统 build ID 为
`e659f8d729c504e5`，默认 FD 256、匿名 VMA 256、其他 VMA 512，启用
`--vm1-probe`，保留现有 COW fork。运行前后逐项核对 2,524 个源码摘要和
328 个系统/SDK 产物摘要，均相符，其中包含 258 个配套 native SDK 产物。

四个真实 QEMU 入口全部通过：VM2 pages 9 项、VM2 foundation 10 项、VM3
lifecycle 3 项、VM3 native/newlib libc 5 项，共 27 项。覆盖真实保护 fault、
staging/publishing 取消、cross-page pin、timeout/wake 竞争、同进程线程仲裁、
fork 分配失败回滚、隐藏页内容、exec 替换及精确回收。四组初始资源都是
`(free=129455, tasks=4, completions=1)`；foundation 最后主动结束额外 demo
进程后，其 idle 情形的基线及恢复都是 `(129477, 3, 1)`。

使用 QEMU 11.1.3 / TCG / `pc-i440fx-10.0` / 单 CPU / 512 MiB，探针由
GCC/G++ 16.2.0、Binutils 2.47.20260726 和同一系统自带的 native/newlib SDK
编译。可重现的系统构建及四条 runner 命令、原始日志、精确检查名称、执行时间、
产物绑定和导出说明见[新公开回执](../reports/foundation_vm_combined_20261129/README.md)。

四份 runner report 仅将 QEMU 命令中的宿主路径转换为明确模板；原报告摘要保留在
单一根清单，所有串口、QEMU、runner 日志和执行回执保持原字节。未改写任何历史
冻结证据，也未把 build-time `not_run` 字段更改为成功。该次四组运行无失败项。

未运行 VM2 长 4,096 位置 sweep/icount、dash、独立 threaded SDK、GNU libc、
Qt、独立 COW2 父先退出情形、SMP、物理硬件及长期压力。VM3 自身 fork-OOM
扫描已随两轮 lifecycle 执行。结果不覆盖另一套 FD512/VMA512/1024 配置，
也不单独认领 V1–V7 完整 VM 资格。后续整合以各自系统及 SDK 的独立证据为准；
不需要为本组通过结果修改生产源码。

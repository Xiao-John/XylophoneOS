# F31 原生 BIOS 组盘和内核编译检查点

[复现步骤和范围](../../work_log/97097abb_f31_x86_64_bios.md)。

- `checkpoint.json` 记录客体内核源与工具绑定、已完成的编译阶段、输出摘要、资源回收和最新续跑盘摘要。
- `bios.json` 记录在已核验的检查点副本中复用初始系统内核，再编译 BIOS 引导阶段、组盘、核对并启动的结果。`kernel_reused_sha256` 标识复用的内核。
- `binding.json` 记录双亲、合流树、源码叠加、原始串口摘要、脱敏规则和机器参数。`snapshot_repeat.json` 记录从双亲重建系统的重复性。`snapshot_recheck.json` 记录合流函数参数化后再次导出并完整核对源输入的结果。`sdk_differences.json` 列出两个 SDK 归档与成员清单的差异。
- `host_inputs.json` 包含输入拒绝、用户模块引用和编译对照。`host_checkpoint.json` 记录七项拒绝续跑、宿主重放全部 30 个内核对象与 LOAD 比对、已完成的客体内核对象去调试后的逐一对照。
- `bootstrap_objects.json` 补充核对这五个客体对象和初始系统构建目录中对应的中间对象。
- `driver_diagnostic.json` 是先前长命令启动 C++ 前端失败的记录。`host_checkpoint.json` 中的 `driver_comparison` 逐一核对 27 项完整和短命令。
- `trace_interleaving.json` 是先前四核串口交错和同一组盘输入重试的诊断。
- `tools_serial.txt` 和其余编译阶段的串口记录对应检查点。`assemble_serial.txt` 对应客体组盘。`boot_1_serial.txt` 和 `boot_4_serial.txt` 分别是组盘后的单核与四核启动。

JSON 中的客体命令以 `${XOS_GUEST_ROOT}` 标识虚拟机根目录。去掉这个标记即可还原 XOS 命令与原始回执。`binding.json` 记录原始回执摘要和转换次数。

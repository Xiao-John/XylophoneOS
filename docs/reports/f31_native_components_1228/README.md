# F31 原生系统组件重建

[复现步骤和范围](../../work_log/2c064f6b_f31_xypm_wc.md)。

- `results.json` 为客体两轮构建、25 项命令、SDK 和工具输入以及读回文件摘要。四张链接图的有序 LOAD 清单保存在 `outputs` 下。
- `a_serial.txt` 和 `b_serial.txt` 是两次独立冷启动的派生串口记录。第一轮构建 wc、xypm 并安装源码包。第二轮先复用其产物，再重编到独立目录。
- `binding.json` 列明源码基线与叠加文件、GNU Make 源验证状态、原始串口摘要及转换规则。
- `snapshot_repeat.json` 记录换根目录后的独立系统构建对照。`snapshot_recheck.json` 记录将合流父提交与目标树参数化后，交付脚本重新导出每个输入并校验系统的结果。
- `binutils_cross_build.json` 是另用 Virtio 配置的 SDK 在宿主交叉编出的九件原生工具。客体两轮均使用发行 Seed。
- `host_rejections.json` 是六项生产输入替换和链接图负例。

JSON 中的客体命令以 `${XOS_GUEST_ROOT}` 标识虚拟机根目录。去掉这个标记即可还原 XOS 命令与原始回执。`binding.json` 记录原始回执摘要和转换次数。

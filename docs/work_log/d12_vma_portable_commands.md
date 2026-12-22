# D12 · VMA 客体回执的命令路径模板

VMA 容量验收原样记录编译器和 QEMU 的宿主路径，成功和编译失败的回执都能
复现公开证据扫描的路径告警。现在在写入回执时把工具可执行文件和源码、
系统、输出、工作盘的位置换成占位符，保留实际执行参数、退出状态和资源计数。
QEMU 工作盘路径先按双逗号编码匹配，临时盘目录含逗号时也能正确模板化。

`python3 tests/test_foundation_vma_receipt.py -v` 的两项宿主模拟验收通过。
同一套用例在旧实现上均因公开路径检查失败。既有 QEMU 参数检查一项以及
公开路径扫描、命令模板两套共 22 项检查也通过。

用锁定的 Preview 2 SDK 构建候选 `5e98dd2fdffdddf76bb9a6091c960144413eddc7`，构建 ID 为
`b32ef322d3d41953`。QEMU 11.1.3 TCG 的 BIOS/ATA 客体用含逗号的宿主
临时盘目录启动，五项 VMA 容量与回收检查均通过。生成的回执保留工具选项，
编译器、源码、镜像和临时盘路径均使用占位符。

[客体回执](../reports/d12_vma_portable_commands_20261203/guest.json)、
输入和串口记录由[证据清单](../reports/d12_vma_portable_commands_20261203/manifest.json)校验。

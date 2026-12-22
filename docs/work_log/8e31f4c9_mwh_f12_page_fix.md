# 8e31f4c9 · F12 页操作客体修复

PR #613 的真实guest首次失败在 controlled page map。paging 的通用页操作仍仅接受
高匿名arena，执行域契约要求的低用户窗口被拒绝；现将内部page helper接受范围扩到
既有低用户窗口，调用主体/VMA权限由各机制继续核验。执行域页操作增加local_vm_scope，
在修改PTE前预检VMA分割容量，失败恢复元数据，解除后清理image VMA。

本机build bdbf8509cd1e34da；QEMU 11.1.2（当前锁11.1.3，本轮本机差异明示）。
单核完整F11/F12含pages_tls和100轮通过；四核integration八组通过。固定锁版本验证
由PR的Linux SDK CI执行，结果另记，不把本机运行当作锁版本通过。

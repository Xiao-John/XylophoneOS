# e731e1c0 用户态移植与复验

2026-12-13，沿用草稿 PR #657 的 e8bd092473e9，在同一棵稀疏工作树并行适配第三方程序。
[端口索引](../../src/ports/_local/README.md) 记录使用范围，[逐包证据](../reports/local_ports_20261213/README.md) 记录构建输入、命令、串口和验证结果。

沿用静态 glibc 2.44、GCC 16.2.0、Python 3.12、xos-x86_64-glibc-four-ports-v1。新模块设置 XOS_SDK、XOS_SOURCE_ARCHIVE 和独立 XOS_OUT，
执行各自的 build.py，两次构建比较包和回执。用同一 XPK 顺次执行 guest.py 的五个阶段。
测试按端口加载 guest_cases.py。临时盘自动释放，锁定源码与成品单独保存在本地。
仓库全局 profile 表尚未登记此 SDK，结构校验调用现有 check_port 加入本地 profile。
整体包核对使用 python3 src/ports/_local/batch.py verify --packages "$PACKAGES"。
各模块限制见各自 README。每次独立客体记录仅覆盖对应包和上述配置。

# 38851870 六个静态 glibc 移植包同盘验证

2026-12-22，接续 PR #657 的 `3a70de9f`。收尾原有的 bsd_quiz、clzip、
dos2unix、fortune、gifsicle 和 par，补入[本地包清单](../../src/ports/_local/README.md)。
共新增六个 guest-only XPK，提供九个命令。各端口保留上游声明、离线配方、补丁、
使用示例和测试。两份 BSD 补丁的上下文行按上游制表符缩进，Git 的空白检查按文件配置。

## 构建与验证

在 Python 3.12.15、x86_64-elf GCC 16.2.0 和 glibc 2.44 配套 SDK 上，
从五份锁定上游输入各构建两轮，BSD Quiz 和 Fortune 共用 BSD Games 2.17。
每次分别设置 `XOS_SOURCE_ARCHIVE`、`XOS_OUT`，执行 `python3 src/ports/$port/build.py`，
核对对应回执和 XPK。六对包及回执全部字节相同。另用各端口的 source_lock.json
替代归档，在新输出目录中重跑配方，六次均因摘要错误退出，目录保持为空。

同一测试盘依次检查客体安装、xsh、dash、查询并卸载和重启后复查。
[复现命令、原始串口和输入摘要](../reports/local_ports_20261222/README.md)
绑定系统 `6b494fa976ac5b28`、QEMU 11.1.2 及本地 profile
`xos-x86_64-glibc-four-ports-v1`。两种 Shell 各 48 例，含各 22 个预期非零退出。
安装后核验 82 个受管文件，卸载重启后为零，工作盘的用户文件与输出保持一致。

用 `python3 src/ports/_local/batch.py verify --packages "$PACKAGES"` 核对完整本地目录，
43 个包共 78 个命令、597 个受管文件，合计 64,450,560 字节 XPK，文件路径无冲突。
本轮客体覆盖上述六包组合。43 包全部同盘运行和发行资格未验。
[端口反馈账本](../ports_ledger.md) 记录当前 SDK 的元数据、组、信号、删除及等待接口限制。
后续若更换 SDK，先重新核对 profile，再从锁定源码构建和执行同盘测试。

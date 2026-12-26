# ba36a76a 本地 glibc 用户态移植

2026-12-12，起点为本地 main 的 4c5ff4ee。在一棵稀疏工作树中共用既有静态 glibc SDK。
新增 [20 份独立端口和本地配方](../../src/ports/_local/README.md)，随包携带授权材料、示例和构建回执。
本轮限第三方用户态，底座缺口登记于[反馈账本](../ports_ledger.md)。本地保留包与锁定源码，完成阶段见[实测记录](../reports/local_ports_20261212/README.md)。

实际构建按每个 port 的 source_lock.json 选择 XOS_SOURCE_ARCHIVE，令 XOS_OUT 为 build/local_ports/packages 下各自的目录，
以 Python 3.12 调用各自的 build.py。jp2a 额外指定 XOS_JPEG_ARCHIVE。GCC 16.2.0、glibc 2.44、GNU Bison 3.8.2。
批量核对与原生客体分阶段命令如下，PORTS 为 groups.json 中 core 或 workshop 数组依次展开的端口名。

~~~sh
python3 src/ports/_local/batch.py verify
python3 src/ports/_local/guest.py --image "$XOS_ISO" --xypm "$XOS_XYPM" --dash "$XOS_DASH" \
  --packages build/local_ports/packages --output "$NEW_DIR" $PORTS
~~~

core 五阶段已完成。workshop 双 Shell 的证据来自离线预装的两张 FAT16 盘。后续原生安装和统一复建按要求停止。
packed 组仅打包。全局校验器只读取 config/package，现有 glibc profile 由本地配方显式传入。
本次交付止于本地分支，工作树内可用 batch.py list 查询和核对现有包。

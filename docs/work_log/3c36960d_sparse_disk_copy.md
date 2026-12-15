# 3c36960d · 引导盘与应用盘共用稀疏分区复制

引导盘组装原来逐字节判定 512–2048 MiB FAT32 分区中的零块。
`scripts/make_work_disk.py` 将应用盘已有的 SEEK_DATA/SEEK_HOLE 读取流程
提为公共函数。只对私有格式化输入和新建的定长、全零目标区使用。未提供区间查询时
从剩余偏移继续顺序复制。读取块最大 1 MiB，用同一零缓冲区比较整块与不足一块的尾部。
`scripts/make_boot_disk.py` 和 `scripts/make_application_work_disk.py` 均检查
预期大小。启动源的摘要校验和整盘摘要仍覆盖完整逻辑内容。参见[磁盘引导契约](../contracts/disk_boot.md)。

## 实测和复验

基线 `182b02be94f6a08e26ec3641226e3186a272ca33`，独立模块，无新 ABI 分配。
宿主 macOS arm64、Python 3.12.15、Apple Clang 21.0.0。

同机脚本分别加载基线和新版本的 make_boot_disk，在新建的 513 MiB 稀疏文件上
从 1 MiB 偏移调用 `write_data_partition(out, parent, 1 << 20, 512, None, 0, None)`，
计时包含格式化和输出 flush。每轮重建，三轮耗时（毫秒）如下。

| 版本 | 第一次 | 第二次 | 第三次 | 中位数 |
|---|---:|---:|---:|---:|
| 基线 | 8609.49 | 10459.00 | 13807.81 | 10459.00 |
| 稀疏复制 | 142.04 | 9.71 | 2.84 | 9.71 |

首轮完整文件 SHA-256 均为 `21c043742b7f7d8b679d588d542dc4eded9c5acd025e8d506e42fa35f50d53d6`。
首轮输出实际分配从 2,097,152 字节降至 1,605,632 字节。
计时仅覆盖空白分区生成步骤，未包含整盘哈希。主机负载、文件系统和空洞分布都会影响耗时。

```sh
python3 tests/boot_disk_host.py
python3 scripts/make_application_work_disk.py build/scratch/region.img --fat-mib 16 --application-blocks 256 --uuid 00112233445566778899aabbccddeeff --output build/app_tools
python3 scripts/application_volume_image.py --output build/app_tools --region-start 4096 --region-blocks 256 inspect build/scratch/region.img
```

`tests/boot_disk_host.py` 10 项通过，新增稀疏区间、尾洞、短尾块、相邻分区边界、
不支持查询、部分读取后降级和长度不符。模拟查询检查实际调用次数。
上表使用补齐 EOPNOTSUPP 回退后的最终版本。另一次三轮比较的稀疏复制中位数
为 3.44 ms，摘要同上。16 MiB FAT 前缀与 256 块应用卷组合成功，两个版本
的 17,825,792 字节镜像逐字节相同。离线检查首次误用 info，改用 inspect 后
恢复 sequence 2、snapshot_bytes 88。
本地计时脚本 `build/receipts/measure_copy.py` 使用 `PYTHONPATH=scripts`，
基线把从 `182b02be` 提取 make_boot_disk.py 的目录置于搜索路径最前。
日志在同目录的 baseline_copy、disk_final_copy、disk_final、app_final。
未运行磁盘引导和云平台验收，下一步可复验带文件载荷的磁盘启动。

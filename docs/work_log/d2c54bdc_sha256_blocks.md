# d2c54bdc · SHA-256 直接处理完整输入块

在 `src/user/include/xos/fault_sha256.hpp` 的 update 中，当内部缓冲为空时
直接处理调用方提供的完整块。transform 本身逐字节组装输入字，支持非对齐输入。
需要拼接的部分块仍走内部缓冲。对新开始的 4 KiB 输入省去 64 次整块中转，
共 4096 字节。调用方、填充规则和摘要格式沿用原定义。

## 验证

基线 `182b02be94f6a08e26ec3641226e3186a272ca33`，独立模块，无新 ABI 分配。
宿主 macOS arm64、Python 3.12.15、Apple Clang 21.0.0。
`tests/fixtures/application_volume_host.cpp` 新增未对齐 4096 字节和九种切分
与 Python hashlib 已知摘要的比较。`tests/boot_payload_source_host.py`
以 -iquote 定位项目根目录，修正本机大小写不敏感路径下 VERSION 遮蔽
标准库 version 头导致的原始编译错误。

```sh
python3 tests/application_volume_host.py --sanitize
python3 tests/application_files_host.py --output build/app_files --sanitize
python3 tests/boot_payload_source_host.py --sanitize
```

应用卷 2047 次检查、文件对象和引导载荷读取均通过。载荷夹具覆盖 41,943,373
字节、每遍 11,703 个窗口、3,405 字节尾块、摘要绑定及失败回收。
文件对象脚本首次缺少输出参数，补齐后通过。

本地对照使用同一夹具，基线取自 `git show 182b02be:<path>`，以 `c++ -std=c++20 -O2`
分别编译，交替次序运行 5 轮。报告 std::clock 进程 CPU 时间中位数，限此宿主与输入。
本地复验脚本和原始计时为 `build/receipts/{bench.cpp,bench.sh,metrics.py,bench.log}`。
每轮 2048 次 4096 字节 update 后 finish，累计 8 MiB，69.902 ms 降至 64.692 ms。
另以 Python hashlib 对照起点偏移一字节的输入，两版分别通过 112 个组合。
总长度覆盖 0、1、55、56、63、64、65、119、120、127、128、129、4096、65536 字节，
步长取 1、3、55、63、64、65、511、65536 字节。

合并测试使用本轮五项优化的统一镜像，`python3 scripts/build.py --virtio-block-instance 49`，
x86_64-elf GCC 16.2.0、Binutils 2.47.20260726、NASM 3.02、QEMU 11.1.2 TCG 单 vCPU。
构建号 `b3b46716d234ae97`，ISO SHA-256 `04a8d275531d8de280422be2c45f5807ba0bf58dd6b785efc6b5f79f0f1cf0ad`。各分支单测与整合镜像分开记录。
未运行固定 QEMU 11.1.3、SMP 和物理硬件。
整合树通过 Virtio 块设备三次启动和 UTF-8 argv 交互。此处只作启动和装载路径回归，
客体摘要吞吐率未测。下一步可复验 F26 实际大文件冷挂载。整合镜像生成后只补充了宿主侧的磁盘复制回退和测试检查，客体源码与镜像均保持测试时的版本。

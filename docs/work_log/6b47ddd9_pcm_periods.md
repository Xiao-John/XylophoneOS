# 6b47ddd9 · PCM 单源直拷与双声道混音优化

按[PCM 服务契约](../contracts/pcm_service_v1.md)，源和输出均为 48 kHz 双声道 S16LE。
`src/user/audio/pcm_core.cpp` 按环缓冲边界把写入拆成至多两次复制。每周期
先登记各会话的代际、可用帧和欠载，按有数据的源数选择补静音、单源直接复制
或多源累加后饱和。双声道共用源索引。提交和设备完成仍分开记账。

## 验证

基线 `182b02be94f6a08e26ec3641226e3186a272ca33`，独立模块，无新 ABI 分配。
宿主 macOS arm64、Python 3.12.15、Apple Clang 21.0.0。
`python3 tests/pcm_core_host.py` 通过 ASan/UBSan，
`tests/fixtures/ipc_device/pcm_core_host.cpp` 覆盖环尾短写、分段回读、静音、
左右声道、四路抵消、两周期完成和取消。480 帧周期的混音内层槽位判断按循环
边界从 3,840 次降至单源或空源 0 次、双源 960 次、四源 1,920 次。

本地对照使用同一夹具，基线取自 `git show 182b02be:<path>`，以 `c++ -std=c++20 -O2`
分别编译，交替次序运行 5 轮。报告 std::clock 进程 CPU 时间中位数，限此宿主与输入。
本地复验脚本和原始计时为 `build/receipts/{bench.cpp,bench.sh,metrics.py,bench.log}`。
每轮执行 4096 个周期。每个源每周期写入 480 帧，调用 render 与 complete。
宿主使用自己的内存复制实现，客体产物仍引用 XOS 的 memcpy、memset。

| 源数 | 基线 CPU 时间 | 优化 CPU 时间 |
|---:|---:|---:|
| 1 | 14.717 ms | 1.270 ms |
| 2 | 24.216 ms | 15.517 ms |
| 4 | 42.972 ms | 29.167 ms |

另运行本地 `bash build/receipts/differential.sh`，固定种子 603239，覆盖
10,000 次有不同帧数、暂缓完成、取消和 drain 的调度。两版操作返回值、
每次完整输出缓冲和四路状态快照的拼接 SHA-256 均为
`a1e1692a066f517df3df31345b119611131a2a42084e1ca6c76f5ba32efae215`。

## PCM 客体与对照

合并测试使用本轮五项优化的统一镜像，`python3 scripts/build.py --virtio-block-instance 49`，
x86_64-elf GCC 16.2.0、Binutils 2.47.20260726、NASM 3.02、QEMU 11.1.2 TCG 单 vCPU。
构建号 `b3b46716d234ae97`，ISO SHA-256 `04a8d275531d8de280422be2c45f5807ba0bf58dd6b785efc6b5f79f0f1cf0ad`。各分支单测与整合镜像分开记录。
未运行固定 QEMU 11.1.3、SMP 和物理硬件。
整合镜像生成后只补充了宿主侧的磁盘复制回退和测试检查，客体源码与镜像均保持测试时的版本。

对照构建仍用同一配置，客体源码仅将 pcm_core.cpp 还原为基线。
对照构建号 `1c85f828fea12c00`，ISO SHA-256
`3f2570fcf0bb7b2e59db469819e2e41d56333411a82b42fbcbe6bdf32babc43f`。
本地 `build/receipts/pcm_ab.sh` 首次运行在旧版 Bash 空数组处中断，
改用兼容写法并以 `pcm_resume.sh` 接续。每次在与镜像对应的源码下用新的输出目录。
以下入口复用原始 `tests/pcm_service_guest.py`，选择 Virtio 工作盘，
`ICOUNT=1` 时附加固定指令计时。两种方式使用同一客户端时限和断言。

```sh
PYTHONPATH=tests:scripts XOS_QMP_TRANSPORT=pipe python3 - --system build --output build/pcm <<'PY'
from functools import partial
import os, boot_smoke, pcm_service_guest as test
test.Guest = partial(test.Guest, work_disk_backend="virtio")
if os.environ.get("ICOUNT") == "1":
    base = boot_smoke.qemu_command
    boot_smoke.qemu_command = lambda *a, **k: base(*a, **k) + ["-icount", "shift=3,sleep=on"]
test.main()
PY
```

默认 TCG 计时下，优化版三次和对照一次均通过短播放、四路准入、第五客户端
拒绝和退出回收，随后三个并发幸存者均报告 -305 超时。指令计时下，对照一次
仍超时。优化版首次通过 7 项，含三路独立播放完成、设备重开和真实 WAV 校验，
捕获 429,120 帧，峰值 16,000。第二次在检查窗口内只观察到两个完成标记。
故多客户端按时完成仍为部分验证，无法凭宿主 CPU 时间推定客体时延。
下一步在低负载宿主复跑同一命令并检查服务调度和设备提交节奏。

本地回执目录为 `build/pcm`、`build/pcm_retry`、`build/pcm_after`、
`build/pcm_icount`、`build/pcm_icount2`、`build/control_guest` 和
`build/control_pcm_clock`，各含 report.json 与串口记录。

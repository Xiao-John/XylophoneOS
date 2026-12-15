# bb9987c8 · UTF-8 限长退格与列宽查询

Xsh 和文件行编辑器共用 `src/user/include/xos/text.hpp`。
erase_last 从行尾向前看至多 4 字节，再用现有解码器处理候选字符。
残缺尾段退到起点、零列。非法末字节及多余续字节只删一个字节、一列。
width 在低于区间表首项时跳过该表查找，保留零码点和组合符优先级。
连续删除 159 个 ASCII 字符从 12,720 次解码降到 159 次，按循环边界计算。

## 验证

基线 `182b02be94f6a08e26ec3641226e3186a272ca33`，独立模块，无新 ABI 分配。
宿主 macOS arm64、Python 3.12.15、Apple Clang 21.0.0。
`tests/fixtures/utf8/text_host.cpp` 以原正向解码方式和完整区间查表作对照。
以下命令覆盖 18 类字节组成的 0–5 字节输入，共 2,000,719 例及 0 到 0x10FFFF
间所有码点。第二条命令将可打印标量列宽与仓库锁定的 newlib 源码表比对，
两项均通过。详见[列宽来源记录](0174_terminal_width_alignment.md)。

```sh
c++ -std=c++17 -O2 -Wall -Wextra -Werror -I src/user/include -I src/shared/include tests/fixtures/utf8/text_host.cpp -o build/text_host && build/text_host
python3 tests/unicode_width_consistency.py "$NEWLIB_ARCHIVE"
```

`NEWLIB_ARCHIVE` 指向 `src/ports/newlib/source_lock.json` 锁定的 4.6.0.20260123 归档。

本地对照使用同一夹具，基线取自 `git show 182b02be:<path>`，以 `c++ -std=c++20 -O2`
分别编译，交替次序运行 5 轮。报告 std::clock 进程 CPU 时间中位数，限此宿主与输入。
本地复验脚本和原始计时为 `build/receipts/{bench.cpp,bench.sh,metrics.py,bench.log}`。
320 次完整删除 159 字节 ASCII 行，从 64.049 ms 降至 0.158 ms。

合并测试使用本轮五项优化的统一镜像，`python3 scripts/build.py --virtio-block-instance 49`，
x86_64-elf GCC 16.2.0、Binutils 2.47.20260726、NASM 3.02、QEMU 11.1.2 TCG 单 vCPU。
构建号 `b3b46716d234ae97`，ISO SHA-256 `04a8d275531d8de280422be2c45f5807ba0bf58dd6b785efc6b5f79f0f1cf0ad`。各分支单测与整合镜像分开记录。
未运行固定 QEMU 11.1.3、SMP 和物理硬件。
通过 `PYTHONPATH=tests:scripts python3 build/receipts/guest.py utf8_text_smoke`
运行 `tests/utf8_text_smoke.py`。入口只把 Guest 的 work_disk_backend 设为 virtio，
也可按下列命令复验。

```sh
PYTHONPATH=tests:scripts XOS_QMP_TRANSPORT=pipe python3 - <<'PY'
from functools import partial
import utf8_text_smoke as test
test.Guest = partial(test.Guest, work_disk_backend="virtio")
test.main()
PY
```

`build/utf8_text_report.json` 的 8 项全部通过，包括多字节、宽字符、组合符、
无效输入、argv 与行长边界。下一步可复验 ncursesw 应用。整合镜像生成后只补充了宿主侧的磁盘复制回退和测试检查，客体源码与镜像均保持测试时的版本。

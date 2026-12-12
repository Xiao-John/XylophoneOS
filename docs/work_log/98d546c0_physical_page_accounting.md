# 98d546c0 · 物理页预留计数和页索引复用

`src/kernel/core/memory.cpp` 在置位时统计首次预留，重叠范围只计一次，省去
初始化末尾的全表逐页重读。单页分配共用 claim，用户页 retain 和 release
复用已验证的索引与引用计数，最后一次释放走统一的位图和分配提示回收路径。
对外内存接口和页大小保持原契约。

## 验证与复现

基线为 `4c5ff4ee8322214e951fe8116418c07644c8ee80`。本次宿主为 macOS arm64，Apple Clang 21.0.0。
普通系统由 `python3 scripts/build.py` 构建，x86_64-elf GCC 16.2.0、
Binutils 2.47.20260726、NASM 3.02。下述客体结果属于本轮五项优化的整合树
`ae2fa8d57f97c2f9`，ISO SHA-256
`507394445ad0c8a610075d532a5cadb3c6f31ecff10846573531244088a66174`。
本机 QEMU 11.1.2 TCG，单 vCPU。单独分支的镜像、固定 QEMU 11.1.3 与 SMP 需另验。

- `tests/fixtures/foundation_memory/physical_memory.cpp` 新增 1 GiB 重叠预留、
  失败注入、脏页归零、错误释放、重用和引用边界。计数为宿主夹具的
  physical_pointer 调用次数。初始化从 262,291 次降至 403 次，提示命中时的
  单页分配、增引用、非最终释放、最终释放分别从 6/2/2/6 次降至 5/1/1/4 次。
  下列对照用旧实现运行新增夹具，按预期未达到新上限。
- `tests/foundation_memory_host.py` 改用 `-iquote` 避免大小写不敏感宿主把
  仓库 VERSION 识别为 C++ 标准头。`tests/fixtures/foundation_memory/continuation_grant_teardown.cpp`
  补齐当前任务回收代码调用的 domain_release，验证传入的是夹具任务。该夹具无预算域绑定。
  两处原先的编译错误修正后，物理内存、直映、VMA、grant 生命周期及回滚检查均通过。

```sh
mkdir -p build/old
git show 4c5ff4ee:src/kernel/core/memory.cpp > build/old/memory.cpp
c++ -std=c++20 -O1 -g -Wall -Wextra -Wconversion -Wshadow -Werror -iquote . -Isrc/kernel/include -Isrc/shared/include tests/fixtures/foundation_memory/physical_memory.cpp build/old/memory.cpp -o build/old/physical
build/old/physical
python3 tests/foundation_memory_host.py --sanitize
python3 tests/foundation_vma_host.py --sanitize
python3 tests/foundation_memory_guest.py --system build --output build/opt_ram
python3 tests/cow2_runtime_guest.py --system build --output build/opt_cow
python3 tests/f21_vm_pressure_guest.py --system build --output build/opt_pressure --require-zero-page-release
```

1 GiB 和 5 GiB 客体高位内存与显示恢复、COW 父进程退出均通过。
F21 总入口在 budget_initial_domain 得到 1，夹具预期 0。基线镜像
`382b412d8728337a` 用同一探针的 256 MiB budget 档独立复现。
F28 启动时分配根域，见[启动预算记录](3fb6bf03_f28_launcher_root_budgets.md)。
整合镜像另用该脚本的 compile_probe、FAT32 导入和
`run_profile(system, disk, output, 64, ("decommit", "unmap"), profile)`
单独验证，两个用例均在另一进程观察到零空闲页后恢复 64 页，退出后可用页、
任务数与完成项均回到启动基线。日志在 `build/opt_logs/` 的 core、host2、memory、
cow、vm_pressure 和 old_controls。下一步按 F28 规则单独适配 F21 预算和物理压力夹具。

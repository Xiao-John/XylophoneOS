# 95e9d096 MWH 受控进程页视图与逐批撤销

2026-12-28。接续[原生受控进程](../contracts/mwh_controlled_processes.md)和
[受控换图](5a840b32_mwh_controlled_images.md)。本轮按[页视图契约](../contracts/mwh_controlled_process_views.md)
在 x86-64 执行域提供子栈选择和驻留页共享。Linux 启动、等待及文件动作另见
[glibc posix_spawn](18682eff_mwh_linux_glibc_posix_spawn.md)。

## 实现

- [op40](../../src/shared/include/xos/execution_domain_abi.hpp)独立返回 v11、
  240 字节、features=8191、页批上限 16 和栈对齐 16。SDK 复核整个回执，
  v9、v10 的独立查询保持原值。
- [op41](../../src/kernel/arch/x86_64/execution_processes.inc)沿用空白子目标、
  控制者与代理代次、主线程、预算、发布及完成槽检查。子绑定在分批构造期间
  记录父绑定、父 token、扫描位置和子栈。零栈字段保留给 op36。批间换操作、
  换栈或恢复父目标均会被拒绝。内核只在子栈下方有 16 字节可写空间时准入。
- [x86 页表](../../src/kernel/arch/x86_64/paging.cpp)保留 op36 的私有复制，
  新页视图对现驻页按原权限各增一次物理引用，遇到私有 COW 意图时回收构造。
  父子各有页表和映射账本。仍共享的叶子不能经另一个映射改为可执行。
  两边均可独立先解除映射，最后一个引用负责释放。配对中的目标不再创建进程
  快照或新页视图。绑定退休或任一方换图时解除配对。
- [原生夹具](../../tests/fixtures/mwh/controlled_views_broker.hpp)使用已有真实
  汇编程序，另设用户栈并核对栈标记、FS、子写父读、父原子写子读。
  父子各先解除一页，随后在另一方读写同一页。核对控制者越权、无效绑定、
  陈旧 token、错误字段、对齐、缺失栈空间、单次发布、换栈和操作冲突、
  提前终止、代理退出和父撤销。每个有效子进程只允许领取一次完成记录。

## 实测

普通与 ASan/UBSan 两轮宿主都得到 `binding=120 table=1936`。完整字段逐位变异
分别拒绝 v9 的 1,632 项、v10 的 1,760 项、v11 的 1,888 项及不可用查询。
普通 SDK 的实际清单与两份 SDK 构建脚本声明一致。线程 SDK 本轮核对声明。
固定输入的许可检查通过 2,679 项源码及 19 项许可材料。三个内核 `.inc`
另经 `license_policy.check_source` 核对。既有 Vim 运行库审查项仍开放。

先导回归中原有进程夹具仍把 op40 当作未知操作。新查询在缺少输出缓冲时
正确返回 address。夹具的未知操作检查改用 op42，并重建全部正式输入。

| vCPU | 原生集成 | 发布批数 | 撤销边界 | 最后资源 |
| --- | --- | --- | --- | --- |
| 1 | 68/68 | 176 | 1–175 | [129356, 3, 1] |
| 4 | 68/68 | 176 | 1–175 | [129355, 3, 1] |

四核实际陷入 CPU [0, 1, 2]，记录 6 个不同的跨核恢复组合。

两档本次新增的页视图均首次通过。四核原生集成的既有 `live_vm` 回归中，
83 次更新里有一次在确认等待超出 10 ms 限额时拒绝。日志记录 CPU 0 等待
CPU 2 用时 52,677,113 ns。第 30 步 op9 返回 −7，夹具检查原映射及原字
826366255 仍在，随后重试成功。保留原始 `passed_after_recovery` 结果。
同一内核、SDK、源输入和全部 ELF 另行对四个页面更新场景做四核严格复跑，
分别为 42、12、13、16 次，全部首次成功，资源回到 [129355, 3, 1]。

按批号减一后模八把所有未完成边界分组。第 k 个边界先在真实子目标执行 k 次
op41，再按同组顺序交替使用控制者 sys19 或代理撤销。每次检查旧绑定拒绝、
父数据和 token 完整，重新预留后从第一批开始。每组最终完整发布一次。回放
核对各组结束时的撤销次数、最终批数以及八组边界合并后无遗漏、无重复。
串口记录每组最终批数和实际撤销次数。结果中的批号列表由这些计数与
夹具的固定分组规则复算，逐次操作的返回值由客体内夹具现场检查。
离线检查还把每组父 PID 和最终子 PID 之间的实际中止记录逐一核对。
`staged_reclaims` 每行依次保存撤销边界、对应原生 PID 与回收日志页数，
覆盖全体 175 个中止的预留子进程。
资源列依次表示空闲页、任务及完成记录。回收采样与原始串口见
[报告](../reports/mwh_linux_spawn_1228/README.md)。

## 跨架构

先用 Clang 交叉编译 AArch64 的通用内核 8 个对象、加载器 4 个、SDK 6 个、
共享运行时 1 个、额外绑定和 SDK 头检查 1 个，均核对 ELF e_machine=183。
再以 `b2b578c5` 为基线，把本轮四个共享头放入独立 ARM 原生构建。首次发现
六参数页复制函数与新增默认参数会使 ARM 调用出现二义性。保留六参数
`copy_user_pages_batch`，op41 改用专用 `view_user_pages_batch`，修正后重建通过。
共复查 206 项实际源输入与 15 项产物，含 10 个用户映像，系统
`871abbe05f5e1d27`。这是 AArch64 原生构建验证，执行域运行验证使用 x86-64。

## 固定输入与复跑

[输入](../reports/mwh_linux_spawn_1228/inputs.json)记录四套源码基线、覆盖路径与
逐项摘要。本轮 x86 源码覆盖 25 项，系统 `d51003b0f2e6a521`，3,265 项源输入和 360 项产物。
v10 的 `6b715ba41e0aeff4` 重核 3,223 项源输入及 360 项产物。v9 的
`cb82d125ababd8df` 重核 3,204 项源输入及 360 项产物。原生运行器另记录宿主
仓库当时的 HEAD，冻结输入以此次独立源码与系统清单为准。

| 固定项 | SHA-256 |
| --- | --- |
| v11 系统清单 | `9c658a54620f2d9a8422801aca7285ed8e3c6af0b67592e4a7e826cbe08c687a` |
| v11 安装盘 | `4a4fa448527dfe863fae14ddfeeb39aee6bf48ea61ba589c739efc7db769fa5d` |
| v11 SDK 清单 | `175aa2b5798114f28dbff335a01742e317a52431ac412b715a03ceb7bdc7dbce` |
| domain_probe.elf | `cb299dd929a29f5bf257ce505b3043fd3b92c017582ce73d03f38a671503a96d` |

macOS arm64，Python 3.12.15，Apple Clang 21.0.0，Homebrew Clang 23.1.8，
x86_64-elf GCC 16.2.0，GNU binutils 2.47.20260726，NASM 3.02。
实际运行 QEMU 11.1.2 TCG，512 MiB，PC BIOS。工具链清单给出的 QEMU 为 11.1.3。

从首次收录本次实现的提交复跑。`OUT` 指向此仓库内独立的新目录，使用绝对路径。
下面的命令使用各树独立配置，v9 和 v10 分别取 `f0033247` 和 `0cafa355` 的覆盖文件。
如果当前源码已演进，v11 使用输入记录中的 Git blob 编号取回原件，
并再次核对 SHA-256。

```sh
set -eu
mkdir -p "$OUT"/{xos,compatibility,compat_images,arm}
git archive e1d49490 -- Makefile VERSION LICENSE NOTICE src scripts tests config licenses \
  docs/contracts/abi_registry.md | tar -xf - -C "$OUT/xos"
git archive 1baeaddd -- Makefile VERSION LICENSE NOTICE src scripts tests config licenses \
  docs/contracts/abi_registry.md | tar -xf - -C "$OUT/compat_images"
git archive b151c41d -- Makefile VERSION LICENSE NOTICE src scripts tests config licenses \
  | tar -xf - -C "$OUT/compatibility"
git archive b2b578c5 -- Makefile VERSION LICENSE NOTICE src scripts tests config licenses \
  | tar -xf - -C "$OUT/arm"
python3 -B - "$OUT" <<'PY'
from pathlib import Path
import hashlib, json, subprocess, sys
items = json.loads(Path('docs/reports/mwh_linux_spawn_1228/inputs.json').read_bytes())
for tree in ('xos', 'compatibility', 'compat_images', 'arm'):
    item = items['aarch64_build' if tree == 'arm' else tree]
    for name, digest in item['overlay_sha256'].items():
        commit = item.get('overlay_commit')
        if commit:
            data = subprocess.check_output(['git', 'show', commit + ':' + name])
        else:
            data = Path(name).read_bytes() if Path(name).is_file() else b''
            if hashlib.sha256(data).hexdigest() != digest:
                blob = items['xos']['overlay_git_blob'][name]
                data = subprocess.check_output(['git', 'cat-file', 'blob', blob])
        assert hashlib.sha256(data).hexdigest() == digest, name
        copy = Path(sys.argv[1]) / tree / name
        copy.parent.mkdir(exist_ok=True, parents=True)
        copy.write_bytes(data)
PY
export XOS_QMP_TRANSPORT=pipe
for tree in xos compatibility compat_images; do
  (cd "$OUT/$tree" && python3 -B scripts/build.py --quiet-demos-on-launch)
done
(cd "$OUT/arm" && python3 -B scripts/build_aarch64.py --build-dir build/aarch64)
cd "$OUT/xos"
for test in mwh_process_profile_host mwh_execution_domain_table_test; do
  for extra in '' '-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer'; do
    c++ -std=c++20 -Wall -Wextra -Werror -O1 -g $extra -Isrc/shared/include -Isrc/user/include \
      "tests/$test.cpp" -o "$OUT/$test"
    "$OUT/$test"
  done
done
for n in 1 4; do
  python3 -B tests/mwh_execution_domain_guest.py --system build --cpus "$n" \
    --output "$OUT/domain$n" --integration
done
python3 -B tests/mwh_execution_domain_guest.py --system build --cpus 4 \
  --integration --strict-page-updates --case live_vm --case live_vm_read_fault \
  --case live_vm_none_fault --case live_vm_unmap_fault --output "$OUT/strict4"
```

原生集成模式原有的百轮压力、绑定容量和复制配额另有专门入口，本轮未运行。
回滚时先关闭页视图消费者，结束活动实例，再替换内核与 SDK。

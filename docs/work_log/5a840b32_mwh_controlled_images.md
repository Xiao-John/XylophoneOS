# 5a840b32 MWH 受控进程原子换图

2026-12-28。F13-D3，x86-64 执行域。接续[受控进程](../contracts/mwh_controlled_processes.md)，
分配见[登记](../contracts/abi_registry.md#f13-d3-受控进程映像替换)，布局、权限和
生命周期见[换图契约](../contracts/mwh_controlled_images.md)。

## 选择与行为

代理需要让停在系统调用处的目标继续使用原 PID、TID、亲子关系及待领取结果。
按页覆盖旧图时，中途失败会使原程序无法继续执行。本次沿用已有构造目标、页预算
和完成槽，先建立第二份独立地址空间，最后在调度器临界区内一次性交换。控制者在
用户态读 ELF 并准备栈。内核只接收两个绑定、已交付的原 token 与 24 字节入口。

- [共享定义](../../src/shared/include/xos/execution_domain_abi.hpp)与
  [用户 SDK](../../src/user/include/xos/execution_domain.hpp)增加 op38 的完整 v10
  查询、op1 的独立标志 4 和 op39。v9 回执仍单独查询。普通与线程 SDK 构建器均
  记录查询版本、长度、操作号、入口长度与绑定标志。
- [绑定表](../../src/kernel/core/execution_domain.hpp)和 x86-64 的
  [分派](../../src/kernel/arch/x86_64/execution_domain.inc)、
  [构造检查](../../src/kernel/arch/x86_64/execution_processes.inc)、
  [提交](../../src/kernel/arch/x86_64/execution_images.inc)验证控制者、代理、
  预算、唯一在世主线程、阻塞状态、入口和权限。拒绝时保留原映像和 token。成功后
  映像代次加一，重设堆、栈、FS、通用寄存器和 FPU，旧图由从未运行的阶段目标
  携带并回收，控制者收不到该阶段的独立完成结果。
- [原生夹具](../../tests/fixtures/mwh/controlled_images_broker.hpp)配合
  [新入口](../../tests/fixtures/mwh/image_entry.S)覆盖未确认阶段、不同代理、错误
  绑定、错误入口、旧 token 与旧现场拒绝。成功路径核对身份、旧地址失效、TLS、
  XMM 和 x87 状态、栈字、首参以及返回值。控制者中止和代理撤销后继续原程序，
  另测代理退出时整组回收。文件清单与每份字节摘要见[输入](../reports/mwh_linux_execve_1228/inputs.json)。

## 固定输入与复跑

系统基线为 `1baeaddd`，在隔离目录覆盖 27 项，26 项被系统清单收录。
`tests/fixtures/mwh/image_entry.S` 由原生运行器另行固定、汇编及联接。
旧系统基线为 `b151c41d`，其系统清单另有 21 项与 `f0033247` 对应。
重算了两份清单的全部源码与产物，分别为 3,223 / 360 项与 3,204 / 360 项。
原生运行器另记宿主仓库当时的 HEAD，其值随并行提交变化。归属按上述冻结输入、
系统清单及运行器逐项摘要确定。

| 固定项 | SHA-256 |
| --- | --- |
| v10 源码 | `6b715ba41e0aeff4658c0a6af22883548037f5e2ca746020b14ab0c25847d4f7` |
| v10 系统清单 | `6eccd1d9128287a9e6a1defda59198128effbd9f8afe19c7c46198a411e9e60a` |
| v10 ISO | `3d9f6ca3a316a863f53219392fa464bb25a2b73a1764501e65db2dbc09856e33` |
| v10 SDK 清单 | `296adc2bdf2ab96a73338c6ba0590f53918389f12895016e3c063bfd97dab4bb` |
| 原生 domain_probe.elf | `1c7c6360ffdd67328c4eecb6711bb4809e1360785ec19897117445e12e946d70` |

macOS 27.3 arm64，Python 3.12.15，Apple Clang 21.0.0，Homebrew Clang 23.1.8，
x86_64-elf GCC 16.2.0，GNU binutils 2.47.20260726，NASM 3.02。实际运行
QEMU 11.1.2 TCG，512 MiB，PC BIOS。构建清单的工具链声明列出 QEMU 11.1.3。

复跑时从 `0cafa355` 读取 27 项覆盖文件。`OUT` 指向此仓库中独立的新目录，使用绝对路径。
命令重建本轮 v10 和另行复用的 v9。主程序对照的输入准备和启动命令见
[Linux 工作记录](0395c896_mwh_linux_execve.md)。

```sh
set -eu
mkdir -p "$OUT/xos" "$OUT/compatibility"
git archive 1baeaddd -- Makefile VERSION LICENSE NOTICE src scripts tests config licenses \
  docs/contracts/abi_registry.md | tar -xf - -C "$OUT/xos"
git archive b151c41d -- Makefile VERSION LICENSE NOTICE src scripts tests config licenses \
  | tar -xf - -C "$OUT/compatibility"
python3 -B - "$OUT" <<'PY'
from pathlib import Path
import hashlib, json, subprocess, sys
inputs = json.loads(Path('docs/reports/mwh_linux_execve_1228/inputs.json').read_bytes())
for tree in ('xos', 'compatibility'):
    item = inputs[tree]
    for name, digest in item['overlay_sha256'].items():
        commit = '0cafa355' if tree == 'xos' else item['overlay_commit']
        data = subprocess.check_output(['git', 'show', commit + ':' + name])
        assert hashlib.sha256(data).hexdigest() == digest, name
        f = Path(sys.argv[1]) / tree / name
        f.parent.mkdir(exist_ok=True, parents=True)
        f.write_bytes(data)
PY
export XOS_QMP_TRANSPORT=pipe
for tree in xos compatibility; do
  (cd "$OUT/$tree" && python3 -B scripts/build.py --quiet-demos-on-launch)
done
cd "$OUT/xos"
for test in mwh_process_profile_host mwh_execution_domain_table_test; do
  for options in '' '-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer'; do
    c++ -std=c++20 -Wall -Wextra -Werror -O1 -g $options \
      -Isrc/shared/include -Isrc/user/include "tests/$test.cpp" -o "$OUT/$test"
    "$OUT/$test"
  done
done
for n in 1 4; do
  python3 -B tests/mwh_execution_domain_guest.py --system build --cpus "$n" \
    --output "$OUT/domain$n" --integration
done
```

## 实测与边界

普通及 ASan/UBSan 两轮宿主均得到 `binding=104 table=1680`。独立构造 v9、v10
线格式，分别拒绝 1,632 及 1,760 个单比特变体和不支持查询的返回。两份 SDK
构建脚本的 v9/v10 字段与实际导出的普通 SDK 一致。线程 SDK 本轮只核对构建描述。

最初源码子集未携带 `licenses/open_items.json` 引用的旧报告，许可核验中止。
在同一构建树的独立副本中补入 `1baeaddd` 的对应报告与契约后，
`python3 -B scripts/license_audit.py --build build` 核对 2,640 项源码和
19 项许可材料，通过。三个内核 `.inc` 和独立入口汇编另用
`scripts/license_policy.py` 的 `check_source` 核对。原有 Vim 运行库审查项保持开放。

| vCPU | 原生集成 | PID / TID | 阶段 PID | 代次 | 命令后资源 |
| --- | --- | --- | --- | --- | --- |
| 1 | 56/56 | 188 / 249 | 189 | 1→2 | [129359, 3, 1] |
| 4 | 56/56 | 188 / 249 | 189 | 1→2 | [129358, 3, 1] |

两档的现场恢复都完成八轮，运行时页面更新全部首轮成功。四核记录到陷入 CPU
[0, 2, 3]，跨 CPU 恢复日志记录 6 组发起与所属 CPU 配对。内核对每对只记录首次。

首次离线复核曾假定所有命令只有一次采样。检查四核完整串口后确认，原有
contexts_controller_exit 首次统计为 [129250, 4, 1]，延后回收 PID 49 后
第二次回到 [129358, 3, 1]，符合原生运行器等待回收的约定。公开结果保留
这两次读数，重放逐次核对。两档所有新增换图场景均在首次统计时恢复基线。

原始串口和重放见[报告](../reports/mwh_linux_execve_1228/README.md)。资源依次是
空闲页、任务、完成记录。四个换图场景逐一删除或重复 profile 行和结果行，
每档 16 份副本均遭重放器拒绝。初期使用修改过的夹具与旧系统清单时运行器按
输入差异拒绝。最终在上述冻结树内完成构建和验证。

集成档省略百轮压力、绑定容量和复制配额专项。未注入物理页耗尽，未验证多线程
同时换图。下一步可在阶段构造过程加入逐页分配失败回放，逐次观测旧 token、
预算与临时目标回收。回滚前结束使用换图的实例，再配套更换内核、SDK 与代理。

# F13-C1：受控上下文保存现场

状态：passed_subset，交付PR #637；基线 main `4c5ff4ee`。本组补齐指定 broker 对已 delivery
上下文的完整用户现场读取与校验恢复，供后续用户态信号帧使用。

## 协作占用

- 主 agent：`src/shared/include/xos/execution_domain_abi.hpp`、
  `src/user/include/xos/execution_domain.hpp`、内核 `execution_domain.inc` 与
  新增架构现场 helper、SDK 登记、专项契约、本记录和最终串行构建/客体验证。
- fixture agent：认领后负责 `tests/fixtures/mwh/domain_probe.cpp`、新增
  `context_frames.S`、`context_frames_broker.hpp` 与 `tests/mwh_execution_domain_guest.py`，
  只修改夹具和 runner。
- signal review agent：`tests/mwh_context_frames_host.cpp` 与
  `tests/mwh_context_frames_host.py`，直接消费生产helper的host/sanitizer检查。
- mechanism review agent：只读审查权限、owner 唤醒与失败边界。

## 接口认领

sys128 operations21–23、独立 v4/128-byte 查询、v1/768-byte x86-64 现场；
完整形状、身份、权限、验证与回滚见
[契约](../contracts/mwh_context_frames.md)。旧查询/操作布局保持各自版本。

## 验证计划

直接包含生产验证 helper 的 host/sanitizer 边界检查；实际单核与四核 guest
执行寄存器/TLS/x87/XMM 往返、受控改址、非法输入后重试、单次 token、
未发布上下文回滚与退出回收；回归既有受控上下文/等待及真实 glibc pthread。
实际结果与身份见下节及[证据目录](../reports/mwh_context_frames/README.md)。

## 首次实际运行与夹具修订

执行源 `27a75c9d`、system/SDK `7d79848fac9f3756`：单核全37项与动态10项
通过。首次四核全30项行为和精确回收通过，但runner最终缺少远owner的新增恢复
证据，记录failed，实际只有cpu2/owner2；原报告/串口保留。相同源的固定QEMU
11.1.3 CI `48236932019`（合成merge `a7e94e9a`）通过37/30项与两组动态10项，记录到cpu2/owner3恢复，
其成功不覆盖本地失败。两者说明原夹具的远核场景依赖调度时机。

夹具修订保留远owner硬断言，让parent实际运行纯用户态heartbeat，broker以held
worker token确认进展后再snapshot/restore。新增bit63为1的RAX和FCW/MXCSR/
RFLAGS改值的实际目标观察；内核实现保持原逻辑。修订版须重新构建并绑定资格。

## 最终实际资格

执行源 `7ccdb5b2b62b7f40cebc804c0cba240a7dd1eb35`，system/SDK build
`9844bd656887db44`，全部2762项构建输入与该Git树匹配。后续报告提交仅含文档，
不改绑原执行源。本地Python3.12.15、GCC16.2.0、Binutils2.47.20260726、NASM3.02、
QEMU11.1.2；host sanitizer使用Apple clang21.0.0。实际命令：

```sh
python3 scripts/build.py --output-dir "$MWH_FRAMES_SYSTEM"
python3 tests/mwh_context_frames_host.py --sanitize
python3 tests/mwh_linux_threads_host.py --sanitize
c++ -std=c++20 -Wall -Wextra -Werror -Isrc/shared/include tests/mwh_execution_domain_table_test.cpp -o "$MWH_FRAMES_TABLE"
"$MWH_FRAMES_TABLE"
python3 tests/abi_doc_consistency.py
python3 tests/mwh_execution_domain_guest.py --system "$MWH_FRAMES_SYSTEM" --output "$MWH_FRAMES_STATIC_1" --cpus 1
python3 tests/mwh_execution_domain_guest.py --system "$MWH_FRAMES_SYSTEM" --output "$MWH_FRAMES_STATIC_4" --cpus 4 --integration
python3 tests/mwh_dynamic_guest.py --system "$MWH_FRAMES_SYSTEM" --inputs "$MWH_INPUTS" --thread-inputs "$MWH_THREAD_INPUTS" --output "$MWH_FRAMES_DYNAMIC_1" --cpus 1
python3 tests/mwh_dynamic_guest.py --system "$MWH_FRAMES_SYSTEM" --inputs "$MWH_INPUTS" --thread-inputs "$MWH_THREAD_INPUTS" --output "$MWH_FRAMES_DYNAMIC_4" --cpus 4
python3 scripts/license_audit.py --build "$MWH_FRAMES_SYSTEM"
```

单核37项/四核30项通过，包括原生命周期/等待回归和新增现场往返；单核保留三组
100轮与35秒等待，四核为明确integration矩阵。新增夹具实际观察全部GPR、bit63
RAX、RIP/RSP、RFLAGS改值、FS寻址与清零状态、x87数据、FCW/MXCSR与全部XMM；
失败输入后完整768字节现场不变，同token可重试，未发布reservation回滚，活计算
同伴与worker独立恢复/退出。四核全套记录cpu3/owner0实际恢复，选定探针另记录
cpu3/owner2、cpu0/owner3。每例资源精确恢复：单核`129329/3/1`、四核`129328/3/1`。
两组动态各10项通过，分别包含两次真实未修改glibc pthread及实际mutex/condition/
join等待和正常robust退出；本组未更改这些输入。原生driver通过Xsh的exec-driver
取得构造权；Dash无此显式测试driver授权入口，未运行Dash路径。

固定QEMU11.1.3 CI [48238483621](https://github.com/Xiao-John/XylophoneOS/actions/runs/48238483621)
对应head `7ccdb5b2`、合成merge `65ea41f086bce004be26d661da91601473ee633c`，
同为37/30项及两组动态10项；实际四核cpu2/owner0恢复。相同pthread ELF使用锁定
官方loader/libc在Linux退出0，七类标记全部通过。原件已下载并逐字节归档。
该head全部7项CI成功；文档提交后的最终PR检查另按实际head核对。

生产helper2378项host断言及ASan/UBSan、既有线程consumer sanitizer、绑定表及
ABI文档检查通过。完整license_audit仍因主线已有`tests/f25_wait_handshake_model.py`
缺SPDX失败，材料/SDK比对此前完成；本组无新第三方依赖，新自研代码Apache-2.0。
普通SDK实际重建；线程SDK更新导出说明，线程SDK完整重建未运行。

DAZ已启用时snapshot拒绝且不写输出仅host/helper覆盖；guest未启DAZ。
跨实例错token、尚未delivery/parked访问沿已有权限路径，新增专门并发竞争、
物理失败注入与唤醒队列满未运行。限定结果不授予Linux信号资格。

## 后续范围

Linux 信号号、pending、sigaction/掩码、signal frame 与 sigreturn 留在用户态。
异步捕获纯计算或已 parked 上下文，以及受控 fork/exec/wait，继续各自独立模块。

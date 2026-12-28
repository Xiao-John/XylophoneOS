<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# 249a3b3f · Xsh 网络与 PCM 驱动管理

2026-12-27 · `codex/driver_manager_design` · 本地起点 `b2b578c5`。
[设计](../plans/driver_manager.md) · [使用说明](../usage/supervisor/driver.md)

## 交付范围

- `src/user/programs/driver_state.hpp` 维护两个常驻槽和一个短任务槽。当前 PID 和本次启动序号
  同时匹配才接收退出结果。每槽只保留上次终态摘要。显式 wait、旧版控制命令及管理器
  都在终端恢复和结果输出前完成记账。
- `driver_manager.hpp` 统一内嵌镜像的启动、prepare_child、sys112 GRANT、私有通道、
  失败回滚及退出收集。成功的发送由接收方消费后关通道。启动失败时分别记下主错误和
  清理结果，等待暂时失败可再次核对。未确认的授权清理继续阻止复用。
- `driver_probe.hpp` 使用原 net2、raw、PCM 协议。验证连接的两端，PCM 还验证会话代次。
  连接、握手、控制和等待退出共享网络 2 秒、声音 3 秒的单调期限。已认证拒绝允许
  显式再试，已发出且未获有效应答的停止请求防止重发。设备隔离仍由内核执行。
- `supervisor.cpp` 接入 `driver list/show/start/stop`，保留旧命令的 PID 回执。
  新入口等到控制查询成功才报 ready。依赖网络或 PCM 的命令从管理记录取 PID，
  xypm 转维护要求明确的停止应答和正常退出。两个构建脚本传入 lwIP、DMA 和封存设备配置。
  内核、公开 ABI 与 SDK 沿用现有实现。交互演示见 `scripts/run_driver_demo.py`。
- 测试新增 `tests/driver_{state,probe,manager}_host.{py,cpp}` 和
  `tests/driver_manager_guest.py`。原 `tests/net_service_guest.py` 改为检查当前
  [网络契约](../contracts/net_service_v2.md) 的 12 个应用槽和一个 controller 槽，
  并核验隔离期间保留的进程身份，见下文。

## 复现

宿主 macOS arm64，Python 3.12.15、Apple Clang 21.0.0、x86_64-elf GCC/G++ 16.2.0、
Binutils 2.47.20260726、NASM 3.02、QEMU 11.1.2，TCG 单核 PC。受信镜像使用既有
lwIP 2.2.1 归档，SHA-256 为 `83729c274c499d3348e9fbbe043a3113f3fa8953e7efddc7c21c7fcbb1f2b7b1`。
从源码根执行以下命令，`XOS_LWIP_SOURCE_ARCHIVE` 由调用环境提供。所有客体输出使用新目录。

```sh
python3 tests/driver_state_host.py
python3 tests/driver_probe_host.py
python3 tests/driver_manager_host.py
lab=build/driver_lab
env -u XOS_LWIP_SOURCE_ARCHIVE python3 scripts/build.py --output-dir "$lab/check_default"
python3 tests/driver_manager_guest.py --system "$lab/check_default" --output "$lab/check_denied" --deny-dma
python3 scripts/build.py --trusted-dma-without-remapping --output-dir "$lab/release_check"
python3 scripts/build_net_lifecycle_probe.py --sdk "$lab/release_check/sdk" --output "$lab/release_fixtures"
python3 tests/net_service_guest.py --system "$lab/release_check" --fixtures "$lab/release_fixtures" \
  --output "$lab/release_stack" --serial-only --revoke-rounds 12
python3 tests/driver_manager_guest.py --system "$lab/release_check" --output "$lab/release_rounds" --stack --rounds 20
python3 tests/virtio_net_guest.py --system "$lab/release_check" --output "$lab/release_raw"
python3 tests/pcm_service_guest.py --system "$lab/release_check" --output "$lab/release_pcm"
python3 scripts/run_driver_demo.py --system "$lab/release_check"
```

## 验证与限制

宿主三组均通过 ASan/UBSan。失联、迟到应答、对端身份错误、清理失败和拒绝重试由模拟
系统调用驱动生产逻辑。静态网络、DNS 探测与 xypm 目录宏组合通过目标 C++ 语法检查，
未做 xypm 下载及转维护客体验收。仅 supervisor 内建适用，dash 无独立程序入口。

本地证据位于 `build/driver_lab/` 各子目录的 manifest.json、report.json 和串口日志。
以下按镜像分别记录。测试脚本也会影响构建号。

| 系统 | build_id | ISO SHA-256 |
|---|---|---|
| 最终受信配置 | `fe60ee399b4625da` | `63d7ae95c9f0c7e08585a0a7a564b347b9d8a791940afc885f15c4b7d694407b` |
| 最终默认配置 | `9eab307e6ed975bf` | `4da4a5ca4e670852b8d69284beeae45a09cf99efbc6d7086c4f7356eeef3fd23` |
| 首轮默认配置 | `7b4f569d003c5237` | `fcbb732cd7bd04cb6c3ce7a43481cd661b0e21f779d64d6ab0301a73641f93fe` |
| 首轮完整受信配置 | `f8b65ca8ea6fdd64` | `20f4c387f3e8a53af6e2007427541ee4b0665a7f9611d67ad229aba05febb4a4` |
| 原始基线对照 | `7c87d221384dd4fd` | `377bb0730170190c5b18d12e5c2549df4a21170e9ed0e87b88e90146ce570c45` |

- `denied` 与最终 `check_denied` 均通过无效实例、缺少网络栈和禁 DMA 检查，两个管理启动均在 policy 阶段返回 -3。
- `rounds` 通过 10 项。包含错误设备类型、空 BDF、实际 ARP/IRQ、网络/PCM 共存、
  播放、交叉启停、重复 wait、异常退出与重新授权拒绝。20 轮后逐次对照基线，
  空闲页 129289、任务 3、completion 1，IPC 池和详情一致。统计只覆盖可见计数。
- `net_raw` 三轮通过。原 PCM 测试 `pcm` 在杀掉一个客户端后，三个幸存者均返回 -305。
  `pcm_repeat` 同镜像复测 7 项通过，WAV 447840 帧、峰值 16000。按 `git archive b2b578c5`
  取原始源码并以相同选项构建，`control_source/build/pcm` 也出现三次 -305。
  这组并发时限仍属部分验证，与[既有现象](6b47ddd9_pcm_periods.md)相符。
- `net_stack` 及原始基线的同名测试都在第九个应用成功接入时遇到旧上限断言。
  将拒绝测试移至 12 个独立应用占满后，保留 8 个连接和 8 个 readiness 页的精确核对。
  探索运行 `net_full` 继续发现旧测试只计算 66 个队列页。根据
  [F24/F27 记录](231ee6e4_f24_f27_integrated_native_runtime_and_storage.md)、
  `destroy_task` 和 `retains_process`，隔离期还保留死亡进程、页表根与预算。
  因此在重新授权前采样，核对多一个进程、completion 已收集、保留页数大于队列
  且不超过运行期占用，随后三次拒绝必须精确恢复该样本。中间构建 `b25f895cf0934a9e`
  的管理器 20 轮通过，后续网络测试因夹具修改触发 source mismatch，未进入客体。

- 最终构建重新绑定测试输入。`release_stack` 通过 14 项和 12 轮撤销，覆盖满载时管理查询、
  60 秒空闲到期、正常重启、故障后拒绝重新授权及平台重启。停止基线为 129364 页、2 个任务、
  0 个 completion。杀掉网卡并收集退出后为 129072、3、0，三次拒绝后保持该样本。
  292 页是含原 owner 的总差值，66 页由两个队列的布局推得，未直接读取 DMA 页计数。
- 同一最终镜像 `release_rounds` 的 10 项与 `release_raw` 的三轮均通过。
  联合启停 20 轮，基线及各轮采样与首轮受信配置一致。`release_pcm` 首次通过前四项，
  三个并发任务均超时，`release_pcm_repeat` 同参数另换输出目录通过全部 7 项，
  捕获 480000 帧，峰值 16000。保留首次失败，未放宽时限。
- 交互启动器在最终镜像上从引导提示符执行 run、demo quiet、driver list，
  依次启动 stack 和 PCM 并逆序停止，两者均 ready 后正常退出，见 `demo_serial.log`。
  早期自动化把启动器提示文字当作客体提示符，导致过早发送 run，改为等待实际提示符后通过。
  最终受信和默认配置的 3209 个源输入一致，两个 ISO 均核对了各自清单中的哈希。
- 额外运行 `python3 tests/pcm_core_host.py` 通过。`tests/application_budget_host.py`
  在 macOS 默认链接和仅加 `-Dweak=weak_import` 时都缺少 8 个可选 hook。
  本地 `CXX` 包装器 `build/driver_lab/macos_optional_hooks` 另以 ld 的 `-U`
  逐个标记这些弱引用后，`--output build/driver_lab/budget_weak` 的真实 loader
  和 supervisor 回调组合两组通过。这项结论限定于该宿主链接配置。

下一步可对 PCM 并发超时分离服务调度、写入和设备完成时间。M2 自动发现、动态装卸、
热插拔、AArch64、SMP、物理硬件和不受信设备隔离均不在本次验收范围。

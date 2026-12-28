<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# 8b64dd81 · Xsh 驱动管理器的 PCI 启动清单与自动匹配

2026-12-27 至 28 日 · 本地分支 `codex/driver_manager_design`，起点 `b2b578c5`。
[命令手册](../usage/supervisor/driver.md) · [设计](../plans/driver_manager.md) ·
[M1 启停与资源基线](249a3b3f_driver_manager_m1_xsh_pcm.md)

## 实现

- [设备授权 §12](../contracts/device_authorization_v1.md#12-pci-启动清单) 和
  [ABI 登记](../contracts/abi_registry.md) 原分支使用 sys112 v1 operation 13。合流时保留已发布的 XEW 13–15，清单移到 16。下列构建为合流前记录。
  `device_abi.hpp` 增加 32 字节 `device_pci_entry`，请求仍为 64 字节。
  `device_tasks.inc` 验证输入和输出长度、对齐、保留位、地址和调用进程。
  仅初始 supervisor 的第一代映像可读，退出或映像替换期间拒绝。输出按实际尺寸固定，
  成功才复制到用户空间。SDK 封装与普通、线程 SDK 共用的 `device_manifest.py` 已同步。
- `pci_resources.inc` 随资源表冻结类别和修订号，重验实际授权时核对。
  `platform/pc/pci.cpp` 从本次启动的表中取一条身份，读取不接触配置端口。
  返回值仅含身份与索引信息。内核不会根据设备号选择服务。AArch64 virt 无此清单后端。
- `driver_inventory.hpp` 用常量空间读完整张表。上限 1024，要求 BDF 严格递增，
  且计数、索引、身份均有效。读到一半失败时不发布候选。封存盘先归为 `bootstrap`。
  网络匹配 `1af4:1041` 或 `1af4:1000`，类别 02/00。声音匹配 `1af4:1059`，类别 04/01。
  真正可用性由 GRANT、驱动能力检查和认证控制查询分别确认。
- `supervisor.cpp` 将 `driver scan`、`driver auto` 和开机匹配接入 M1 的启动事务。
  完整扫描后 `driver list` 显示本次引导的候选数量。多卡默认要求指定实例，
  安装配置可固定栈模式的网卡。单项失败允许另一项独立启动。已有槽继续使用当前实例，
  切换模式需显式停止。持久恢复期间跳过自动启动。
- `scripts/build.py` 和 `scripts/user_build.py` 将 `--driver-autostart` 写入构建摘要、
  系统清单和 Xsh。默认 `off`，既有静态或 DHCP 安装配置继续按固定实例启动网络。
  交互入口为 `scripts/run_driver_demo.py`。命令与 SDK 行为详见
  [SDK 说明](../e04_loader_sdk.md#m2-只读-pci-启动清单)。

## 复现

宿主 macOS arm64，Python 3.12.15、Apple Clang 21.0.0、x86_64-elf GCC/G++ 16.2.0、
NASM 3.02、QEMU 11.1.2，TCG 单核。PC 网络栈使用本机锁定的 lwIP 2.2.1，
归档 SHA-256 为 `83729c274c499d3348e9fbbe043a3113f3fa8953e7efddc7c21c7fcbb1f2b7b1`。
从工作树根目录执行。先将 `XOS_LWIP_SOURCE_ARCHIVE` 设为该归档路径。每次采用新输出目录。

```sh
d=build/driver_m2/accepted
python3 scripts/build.py --trusted-dma-without-remapping --driver-autostart net,pcm --output-dir "$d/release"
python3 scripts/build.py --trusted-dma-without-remapping --output-dir "$d/manual"
env -u XOS_LWIP_SOURCE_ARCHIVE python3 scripts/build.py --output-dir "$d/default"
env -u XOS_LWIP_SOURCE_ARCHIVE python3 scripts/build.py --trusted-dma-without-remapping \
  --virtio-block-instance 49 --driver-autostart raw,pcm --output-dir "$d/raw"
python3 scripts/build.py --trusted-dma-without-remapping --driver-autostart net,pcm \
  --net-static-profile tests/fixtures/observation_static_network.json --output-dir "$d/pinned"
python3 tests/driver_inventory_guest.py --system "$d/release" --output "$d/release_cases"
python3 tests/driver_inventory_guest.py --system "$d/manual" --output "$d/manual_cases" --manual
python3 tests/driver_inventory_guest.py --system "$d/default" --output "$d/default_cases" --default
python3 tests/driver_inventory_guest.py --system "$d/raw" --output "$d/raw_cases" --raw
python3 tests/driver_inventory_guest.py --system "$d/pinned" --output "$d/pinned_cases" --pinned
python3 scripts/run_driver_demo.py --system "$d/release"
```

`tests/driver_inventory_guest.py` 通过 `bind_system` 核对系统源码、产物、完整 SDK 文件集、
SDK 与系统的构建号。普通应用用同一 SDK 编译 `tests/fixtures/ipc_device/driver_inventory_guest.cpp`，
从临时工作盘执行。覆盖无权限访问、非法结构、无效地址、错误时输出不变和 op12 旧权限。
每个配置的 `*_cases/report.json` 和逐场串口保存在本地构建目录。

## 宿主验证及诊断

- `python3 tests/driver_state_host.py`、`driver_probe_host.py`、`driver_manager_host.py`、
  `driver_inventory_host.py` 均通过 ASan/UBSan。覆盖授权回滚、停止未决、身份、
  清单截断、重复/倒序、计数变化、1024 项上界、指定实例与异常回包。
  `python3 tests/pci_observer_host.py` 通过 23 场，包括只读旧快照和类别单独改变后的复核拒绝。
- `python3 tests/virtio_net_host.py --sanitize` 通过 14 场。
  `python3 tests/virtio_sound_host.py --sanitize --output build/driver_m2/sound_final`
  通过 4605 条断言。首次运行 UBSan 指出测试模型在 32 字节寄存器数组上先加了偏移 36，
  后减基址 24。读、写及 DMA 模型统一先求相对偏移，重跑通过。
  `python3 tests/virtio_block_host.py --sanitize --output build/driver_m2/block_host`
  通过队列回绕、FatFs、4 KiB 块和恢复场景。`tests/abi_doc_consistency.py` 通过。
- Linux 专用 `tests/ipc_device_host.py` 在本机缺少 `MAP_FIXED_NOREPLACE` 及
  `memfd_create`，原脚本未运行成功。仅在本地 `verified/grants_darwin.py` 适配夹具，
  使用临时文件、按宿主页大小建立共享映射、转换模拟地址并识别 Darwin 的只读写入故障。
  同一授权表与物理页分配器通过 8 场。此项证据限于该宿主适配。
- 另从 supervisor 取出 `raw_policy` 和 `autostart`，用本地 `verified/policy_check.py`
  记录调用参数，六种普通配置和四种固定实例配置均符合预期。七组构建参数拒绝检查通过，
  包括不支持的 supervisor、安装配置与 raw 冲突及未知选项。单项策略、DHCP 和旧安装配置单独启动的
  客体组合未运行。

## 平台验证

AArch64 virt 的共享资源表与 Xsh 变动使用以下原生回归。

```sh
a=build/driver_m2
python3 scripts/build_aarch64.py --build-dir "$a/arm_final"
python3 scripts/build_aarch64.py --trusted-virtio --build-dir "$a/arm_trusted"
python3 tests/aarch64_native_smoke.py --system "$a/arm_trusted" --denied "$a/arm_final" --output "$a/arm_native"
```

`ea730c8be79bb948` 和 `bb14de8bfe557788` 共 5 次启动、13 项检查通过。
另在有工作盘的 virt 客体执行 `driver scan`、`driver auto`，两者均返回
`unavailable result=-10`，列表保持空闲，资源样本一致。见 `gates/arm_scan_serial.log`。

## PC 客体与失败复核

- 首轮 `build/driver_m2/auto` 在 5 种设备组合下通过。增加移位网卡、仅声卡、模式冲突、
  固定网卡和手动启动后，上一轮 5 种构建共 13 次引导通过。声卡测试夹具与恢复用例
  变更后在 `build/driver_m2/verified` 重建。PCM 修正后全套 PC 复验使用 `build/driver_m2/accepted`。
- 新增 VirtIO 启动盘时，`final/raw`（`e219b3a72e64b32a`）的首个用例未通过。
  启动清单正确匹配了网卡，实际 GRANT 返回 `device_busy=-5`。通过 QMP `query-pci`
  确认 05.0 的网卡和 06.0 的 VirtIO 工作盘都在 IRQ 10，07.0 声卡在 IRQ 11。
  仅把网卡移到 04.0 或 08.0 又会与声卡共享 IRQ 11。对照
  `platform/pc/pci.cpp` 的 `exclusive_irq` 与 `pci_grants.inc`，网卡需要独占 IRQ。
  QMP 记录在 `final/irq_{4,5,8}.json`。此轮的下一项构建曾中断，已从新目录重建。
- 最终 `raw_cases` 包括两种布局。原布局保留为共享 IRQ 拒绝用例，启动及显式重试
  均在 grant 阶段失败，重试前后可见资源一致，PCM 仍可重启。第二种布局把网络放在
  07.0，轮询式声音放在 05.0，二者进入 ready，PCM 接收 7680 帧。两组都把 06.0
  识别为 `bootstrap`，手动请求此实例返回 `bootstrap_reserved`，Files 仍能同步。
- `release_cases` 覆盖网络与声音共存、无匹配设备、仅网卡、仅声卡、双网卡、
  单网卡移至 07.0、E1000 和持久恢复。双卡无默认选择，显式指定 41 成功。
  唯一网卡移位后按实际实例 57 启动。恢复用例创建事务标记，确认开机时跳过自动启动，
  手动命令也被恢复门阻止。交互入口经过 `run`、扫描、查询、播放、停止和重新启动，
  见 `accepted/demo_serial.log`。

## 生命周期回归命令

```sh
d=build/driver_m2/accepted
python3 tests/driver_manager_guest.py --system "$d/default" --output "$d/denied" --deny-dma
python3 tests/driver_manager_guest.py --system "$d/manual" --output "$d/rounds" --stack --rounds 20
python3 tests/virtio_net_guest.py --system "$d/manual" --output "$d/net_raw"
python3 scripts/build_net_lifecycle_probe.py --sdk "$d/manual/sdk" --output "$d/fixtures"
python3 tests/net_service_guest.py --system "$d/manual" --fixtures "$d/fixtures" \
  --output "$d/network" --serial-only --revoke-rounds 12
python3 tests/pcm_service_guest.py --system "$d/manual" --output "$d/pcm"
python3 tests/pcm_service_guest.py --system "$d/manual" --output "$d/pcm_repeat"
python3 tests/pcm_service_guest.py --system "$d/manual" --output "$d/pcm_third"
python3 tests/virtio_block_guest.py --system "$d/raw" --backend virtio --output "$d/block"
```

- `manual_cases` 先观测两个空闲槽，再执行 `driver auto`，两项都启动并完成查询和重启。
  `rounds` 通过 10 项。20 轮网络和声卡联合启停，每轮都与基线严格相等，
  空闲页 129286、任务 3、completion 1，IPC 池及详情一致。采样限定于可见资源计数。
  `net_raw` 完成 3 轮实际收发、中断、复位和释放，三次采样均为 129264、4、1。
- `block` 通过 5 项。封存盘写入、冷启动核对、只读启动和普通进程拒绝均符合预期，
  只读启动前后整盘哈希一致，宿主离线读取的 8193 字节与客体结果一致。
- `python3 scripts/license_audit.py --build "$d/release"` 核对 15 项已登记材料通过，
  存量 `vim_runtime_ncurses_release_review` 仍在登记表中。
- `pinned_cases` 固定栈实例 41。双卡时只启动 41，仅见 57 时报告 `pin_missing`，
  指定 57 也会被 `static_instance` 拒绝。`default_cases` 在禁 DMA 时仍可扫描，
  两类自动选择均返回 `dma_denied`。`denied` 的 3 项手动命令检查通过。
- `network` 通过 14 项，12 轮撤销均通过。60 秒空闲回收用例测得 60.01 秒。
  服务异常退出后按隔离规则保留 292 页，包含原 owner 和 66 个队列页。连续三次重新授权
  被拒后，空闲页、任务、completion 均与隔离后样本 129069、3、0 一致。重启后可重新使用网卡。
- 在 `release` 上另运行本地 `python3 build/driver_m2/accepted/maintenance.py maintenance`。
  使用同一 SDK 和 `tests/fixtures/package_p2/maintenance_probe.cpp`，关闭演示任务与
  PC Speaker，验证双服务、仅网络、仅 PCM 常驻时维护准入均返回忙 -11。
  `driver stop` 关闭两个服务后，独占写租约、工作进程禁止派生及结束释放均生效。
  两服务重新自动匹配、查询并关闭后，资源仍为 129361、2、0，IPC 池及详情一致。
  5 项检查见 `accepted/maintenance/report.json`，探针 SHA-256 为
  `c858b9618fcaeded47bcf2cb9e5b047f56c192a96c1c2c9ea53162692240aa44`。
  本轮未进行 xypm 在线包下载与安装。

## PCM 并发写入诊断与修正

- `verified/manual`（`5767c261ca305789`，ISO SHA-256
  `ae01ac9ca0b3a2320b04cdbea496b0c211cc7b5010ba8015fad2bf818d4c9eb1`）在
  `verified/pcm` 和 `verified/pcm_repeat` 使用同一脚本和原客户端期限。两次都通过
  短播放与排空、四个应用和保留控制槽、拒绝第五个应用、独立退出回收四项。
  终止第一个客户端后，其余三个客户端两次均返回 `timeout=-305`。三路排空未通过，
  原脚本后续重开与 WAV 校验未执行。[M1 的基线对照](249a3b3f_driver_manager_m1_xsh_pcm.md)
  在未修改的 `b2b578c5` 上也出现过三次 -305。
- 另用本地 `verified/pcm_recovery.py` 检查超时后的控制路径。再次观察到三次 -305，
  `pcm-info` 的会话数从 3 降至 0。`driver show pcm` 确认原服务 PID 10 仍有应答。
  `driver stop pcm` 正常收集退出，`driver auto pcm` 启动第二次尝试 PID 17，
  再次查询、播放 7680 帧、停止均成功。该次 WAV 共 623040 帧，峰值 16000。
  此结果仅确认管理器可在客户端超时后操作服务。详见 `verified/pcm_recovery/report.json`。
- 用 `verified/pcm_diagnostic.py` 从 `pcm_probe.cpp` 生成诊断应用，保留全部请求、
  240000 帧目标和 8 秒期限。在每次写入后累计计数，只在返回后输出阶段与计时。
  以同一 SDK 编译后用 `spawn-file` 启动四个应用。首次夹具等待了错误的 PID 前缀，
  修正为 `xsh: started pid=` 后重试，见 `verified/pcm_diag_group`。终止首个客户端后，
  三个客户端在写入阶段分别收到 224640、224640、225600 帧的成功回执，均在 8 秒到期。
  没有一次 `would_block`。超时请求是否已经生效未知，客户端未重发。
- 原来的 [PCM 服务](../../src/user/programs/pcm_service.cpp) 在收到请求后、发回响应后、
  确认回包已读后都等下一轮。现在先核对上一回包是否已读，再接收一个请求，
  同轮尝试一次非阻塞发送。发送槽满时保留现有响应，未读时保留当前会话状态。
  关闭和停止继续等待消费或期限，轮转起点仍逐轮更新。客户端、采样格式、设备周期、
  500 ms 上限和原压力测试均沿用原设定。`tests/pcm_core_host.py` 通过。
- 仅改轮转的 `complete/manual`（`c38dc6e9dd18629f`，ISO SHA-256
  `2254951880d74b9d35d3e42e19911b0cba9f0053d14bbf77b0dd9d2a5701a1eb`）通过原测试
  7 项。另以 SDK 应用 `complete/limit.cpp` 发送 information 并等到回包可读，
  刻意不接收，用 try_send 观测对端收回会话。180 ms 和 2 秒期限均在 520 ms
  观察到断开，短期限超过[服务契约](../contracts/pcm_service_v1.md)规定的上限。
  最终实现对有效请求取本次请求期限和接收后 500 ms 的较早者。收到时已经过期的请求
  仍返回 timeout。消费确认先于未读超时检查，以免误断开已读客户端。

以下两个本地诊断夹具使用独立工作盘，结果与原测试分开记录。

```sh
d=build/driver_m2/accepted
python3 build/driver_m2/verified/pcm_diagnostic.py --system "$d/manual" --output "$d/pcm_diag_group"
python3 build/driver_m2/complete/limit.py "$d/manual" "$d/limit"
```

`accepted/manual` 最终复测结果如下。

- 原始 `pcm_service_guest.py` 的三次独立引导均通过全部 7 项。每次三个客户端均报告
  240000 帧成功，设备可正常关闭与重开。`pcm`、`pcm_repeat`、`pcm_third` 的
  WAV 分别为 288480、292320、289440 帧，峰值均为 16000。
  九个长播放客户端各记录到 6 至 14 个欠载周期。
- 写入诊断应用前后 SHA-256 均为
  `d6a30890b3863dfee6e551b073731fbf2ae725b9e5cdf8b10521b610ad1a083c`。
  三个客户端各完成 240000 帧，经过 drain、status、close，单调时钟耗时分别为
  4.30、4.33、4.30 秒。记录到 10、13、12 个欠载周期。测量针对该客体的完成时限，
  不代表主机墙钟时间或无欠载播放。
- 期限诊断应用前后 SHA-256 均为
  `91ff9bbdcb4ac2ff73670726e58d67a42eb1bfdd59d2147cf6872a0aa9f5b31a`。
  对于 180 ms 与 2 秒期限的未读回包，客户端分别在 180 ms、520 ms 观察到对端关闭。
  观测值包含请求投递及检查调度。到达即过期的请求收到 -305。及时读取后等待
  350 ms，再发 status 成功。四次检查后控制槽均可用，应用会话数归零。

## PC 构建与证据绑定

以下产物取自 `build/driver_m2/accepted`。5 个配置的 3214 个源码输入逐项一致。最终复核对每个构建分别运行
`tests/shell_launch_support.py` 的 `bind_system` 和 `tests/foundation_memory_guest.py` 的
`verify_system`，核对全部 358 或 359 个产物及 SDK 清单，复核 15 个场景的串口和普通进程探针。
两套 AArch64 系统也再次用 `bind_native` 核对各 210 个输入和产物。

| 配置 | build_id | 清单客体场景数 | ISO SHA-256 |
|---|---|---|---|
| `release` | `fd631d48087b609e` | 8 | `5174b81d657d9c6771314c19be160ea636383fc7898e2281e690d7fe0e2a28ae` |
| `raw` | `83bbf55ec2ab6fdf` | 2 | `fab2010596957d2433408f2083462ec0dedfa6e4f6ecc96d6316f1fd0cc9be49` |
| `pinned` | `3271b3ed4c98a7d2` | 3 | `38ef8ab39c6116414b6309ad2644b76298624388e319725bd73ef8a267430dc5` |
| `manual` | `91ef22e59b0effb1` | 1 | `73d054dd9ca4cce6351744a5b99e81a8632e02f0da95101e0886d813ef3d92f3` |
| `default` | `c02233ba539f545a` | 1 | `c6f28ceb5b2f7826b74e0403c8804cfaded866ba70a5be23d1a36ec9d46de887` |

| 配置 | SDK manifest SHA-256 |
|---|---|
| `release` | `4ed64f54ab8ca2f5a0c58b10dd2f17c9088e45bdd86d43f1265932defbe7583f` |
| `raw` | `45b47e61d750f3361e94deacfd422de5e78746d03c65e521fbca30be81826c42` |
| `pinned` | `dfc821ecefb9a429008183045aca6b8140d6a5d14155b43d3f44285e68994c04` |
| `manual` | `4cd5e19b58f618b1593c3f384c78ce061f88e1e811e2be43b811b1f0f3d115b0` |
| `default` | `31fa8be1b303f51c16c982c95d57d71d8b0c8dc560b968907f89476003281340` |

清单测试脚本 SHA-256 为 `ea469e3460f7c1e5bc1be7fcc1825e4666a77df4522e2f26e560472d10973211`。
5 份 SDK 编出的普通进程探针 SHA-256 均为
`3bffba0c8d71da3e540ecfb5dca59ec18dbaf7ce1e4e79dc4d5602f27de00bce`。

`git diff --check HEAD` 通过。本地复核新增文档链接及锚点 58 处，通过。
`python3 tests/check_public_evidence_paths.py --base HEAD` 扫描全部 42 个变更文件，
结果为 `PUBLIC_READY`，详见 `accepted/paths.json`。

## 当前边界与后续

- 交互入口 `build/driver_m2/demo.command` 选择 `accepted/release`，含受信 DMA、
  lwIP 栈和两项开机匹配。普通构建的开机匹配默认关闭。通过 `driver scan` 读取本次
  启动快照，设备变化在重新引导后可见。失败后由操作者核对状态并显式重启。
- PC 证据限单 vCPU QEMU。本次未运行 SMP、实机、长时间音频负载或热插拔。
  virt 当前返回清单不可用。额外的时序诊断与 Darwin 适配仅保存在本地构建目录。
- 后续可复用 `tests/driver_inventory_guest.py` 的串口断言，分别启动仅网卡、
  仅 PCM、仅 raw 的自动策略及固定 DHCP 镜像。音频继续以一次播放的欠载周期、
  每次设备提交和完成时间衡量调度表现。

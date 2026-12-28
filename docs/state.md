# XOS 当前状态（全局快照）

## 2026-12-28 · 1.0.0 安装介质

[1.0.0](releases/1.0.0.md) 并列提供两张独立安装光盘。AArch64 在 QEMU virt 上通过
[UEFI 安装](work_log/e64b6177_aarch64_1_0_0_uefi_iso_and_dual_release_gate.md)进入原生 Xsh。
x86-64 在空白 Virtio 或 IDE 盘上安装系统和 Mobius 桌面。Apple Silicon 的 XEW
内置同版本 AArch64 客体和 SDK，已修正[副核跟踪混入终端](work_log/a78d35c2_xew_quiet_secondary_cpu_entry_on_the_user_consol.md)。
见[介质构建与实测](work_log/9d12884a_xos_1_0_0_desktop_iso_and_xew_macos_installer.md)。

## 2026-12-28 · PC 发行准备

普通 PC Make 目标和发行候选默认使用受信 QEMU 的 Virtio 工作盘，实例 49。
`make run WORK_DISK_BACKEND=ata` 可复用原盘。安装清单记录后端，解压启动器支持旧 ATA 清单。
[驱动管理](usage/supervisor/driver.md)已合流，sys112 op16 读取 PCI 启动清单。
网卡和 Virtio 工作盘同时挂载时，网络使用实例 57，轮询声卡使用 41。
见[本轮实测](work_log/544b8276_xsh_qemu_pc_virtio.md)和[下一版准备](releases/next_release.md)。

## 2026-12-28 · #699 后本地联调

各组使用独立冻结的系统、SDK 和应用输入。下列范围按各自客体回执登记。

- [常驻桌面](reports/mobius_resident_1227/README.md)与
  [Pumpkin 登录](work_log/1ee86089_pumpkin_mu2_resident_qt_desktop.md)已验证三窗切换和注销。
  [安装应用](reports/mobius_installed_apps_1227/README.md)、剪贴板、通知、文件选择、
  [中文输入与保存](reports/mobius_input_daybreak_1228/README.md)、配色和
  [整套回退](reports/mobius_mu8_profile_1228/README.md)已有实测。
  [五轮单核 TCG](work_log/5e21de60_mu7_integrated_startup.md)桌面首屏中位数
  43.022 秒，Notes 首开中位数 59.461 秒。
  [同轮分段分析](work_log/fd199a02_mu7.md)显示 15 次操作中 Opening 到启动消息至少占首屏耗时 84.16%。
  [发行链接优化](reports/mobius_release_1228/README.md)将四份程序总大小缩减 34.22%。
  新一轮同系统 ATA 独占客体对照中，桌面首屏 17.804 → 13.139 秒，
  Notes 首开 28.795 → 21.389 秒。首屏从会话命令算起。
  [Virtio 等待优化](reports/mobius_io_1228/README.md)后，固定文件首读 13.27 → 1.05 秒，完整桌面与应用启动、注销通过。
  合入 #700、#701 后，本地 `92a68049` 的 [Files 批量读取与设置页延迟创建](reports/mobius_first_frame_1228/README.md)
  在单核 TCG、Virtio 工作盘上五次首屏中位 4.763 秒，最慢 4.798 秒。
  从会话命令到真实扫描输出，同盘完整交互首屏 Virtio 4.659 秒、当时默认的 ATA 7.094 秒。
- MWH 已支持限定的 [fork 与套接字继承](work_log/77391719_mwh_fork_unix_sockets.md)、
  [execve](work_log/0395c896_mwh_linux_execve.md)、[glibc posix_spawn](work_log/18682eff_mwh_linux_glibc_posix_spawn.md)。
  Linux [xwud](reports/mwh_x11_xwud_1228/README.md) 和
  [双顶层窗口](reports/mwh_x11_pair_1228/README.md)已在 Interactium 显示。
  [ClientMessage 和关闭协议](work_log/db52e1e2_mwh_x11_private_clientmessage_and_wm_delete_wind.md)通过宿主测试。
  [单核与四核客体](work_log/d64dd4cc_mwh_xcb_close_guest.md)已用受控桌面验证取消关闭、继续输入、确认退出。
  [双窗实测](work_log/666ac46c_mwh_xcb_window_manager_guest.md)覆盖最小化、恢复和关窗后的焦点。Dock 菜单联动待验。
- [ClarkE 离线整页](work_log/5d30c5cc_clarke_webcore_offline_page_and_qt_viewport.md)完成
  WebCore 静态链接、DOM/CSS、JSC 事件与 Qt 阅读器。三次冷启动共 27 帧，均退出并回收。
  新版另验[正常交互与首帧前关闭](work_log/e2f9a293_clarke_loading_close_guest.md)，两轮均恢复资源基线。
  [本地图册与帮助页往返](work_log/d19e01e9_clarke_qt_webcore_help_round_trip.md)通过客体 11 帧，[取消加载保留书签](work_log/883e8ece_clarke_guest_cancellation_with_retained_bookmark.md)已在客体通过，失败保留旧页通过宿主测试。
- [默认 BIOS](reports/x86_runtime_1228/README.md)在 QEMU 11.1.3 通过 79 项。
  [双架构预合流](reports/dual_isa_runtime_1228/README.md)另验直接 EFI、GRUB、BIOS、
  安装及恢复。[XEW](work_log/653a5183_apple_vz_native_files_cold_reads_through_xew.md)
  在 Apple VZ 单核 AArch64 上验证原生文件操作与冷启动读回。组合树独立复建，#700 单独维护。
- [F31](work_log/2c064f6b_f31_xypm_wc.md)在 XOS 内两次重建生产 wc 和 xypm。
  [客体组盘](work_log/97097abb_f31_x86_64_bios.md)已用初始内核冷启单核和四核。
  [内核重编及串口重放](work_log/be68bf94_f31.md)已验证 3 个汇编对象和首批 4 个 C++ 单元。
  [入口和物理内存管理](work_log/dc2e24d2_f31_core_kernel_main_and_physical_memory_checkpo.md)将 C++ 进度推进到 6/27。
  [core 目录完成](work_log/f252fd28_f31_core_completion_and_native_compile_checkpoin.md)后累计 8/27，下一项 tasks.cpp。
## 2026-12-28 · XEW macOS 内存压力

Apple VZ 客体 `70aaeadd26421c5e` 优先借出用户进程曾经用过的空闲段。
借出 512 MiB 后客体映射脏页减少 511.7 MiB，驻留量保持 684.7 MiB。
常驻控制器已监听系统内存压力。注入事件实测警告缩容与同代次唤醒，
严重压力下空闲实例同步停机、VZ 进程退出、冷启动文件读回。
[实测](reports/xew_pressure/README.md) · [工作记录](work_log/d5f4c19b_xew_memory_pressure.md)

## 2026-12-28 · XEW Virtio balloon

Apple VZ 客体 `07e5da6b332cb38a` 已接入常驻在线调节和空闲借页。
6144 → 512 → 6144 MiB 精确借还 1,441,792 页，12 轮跨队列索引回绕通过。
单独借出 512 MiB 后宿主物理记账仅下降 16 KiB，宿主等量回收仍待验证。
[实测](reports/xew_balloon/README.md) · [工作记录](work_log/8b40de17_xew_virtio_balloon.md)

## 2026-12-28 · XEW 同进程多线程并行与空闲资源

Apple VZ 客体 `86c87824e617f187` 支持 1 至 16 核、512 MiB 至 48 GiB，
受 VZ 和宿主内存容量限制。本机默认 10 核、6 GiB，已实测 16 核、24 GiB 启动。
固定 1 GiB 的同进程八线程计算，单核与十核平均耗时分别为 5.757 和 1.234 秒。
空闲五秒自动暂停，工作请求唤醒。可选空闲同步停机释放内存。
[用法](../tools/xew_macos/README.md) · [实测](reports/xew_adaptive/README.md) ·
[工作记录](work_log/7c240f86_xew_adaptive_resources_and_parallel_threads.md)

## 2026-12-28 · XEW Apple Silicon 多核

Apple VZ 客体 `4dafe48136ee9d5c` 支持 1 至 4 核、512 到 2048 MiB，按进程并行。
本机默认 4 核 1024 MiB。固定四进程计算交叉复测从单核平均 14.199 秒降到四核 6.042 秒。
[配置](../tools/xew_macos/README.md) · [多核实测](reports/xew_smp/README.md) ·
[工作记录](work_log/cadf8421_xew_apple_silicon_smp.md)

## 2026-12-28 · XEW 命令延迟

Apple VZ 客体 `63f12c39c0172ca3` 对活动管道、控制台、socket 和块设备使用有限重试。
同一宿主、同一工作盘种子交叉测量，常驻 `exec hello` 中位数由 87.84 降至 55.59 ms，
60 KiB `exec -i cat` 往返由 464.71 降至 55.05 ms。冷启动约 615 ms。
[原始样本与测量边界](reports/xew_latency/README.md) · [工作记录](work_log/ccabcbf0_xew_command_latency.md)

## 2026-12-27 · AArch64 原生环境与双目标引导

单核 QEMU `virt-10.0` 已从 AAVMF 进入高地址 EL1 和 EL0 Xsh。
`make run_aarch64_work` 启动可持久化的独立工作盘。默认 `make run_aarch64`
禁用工作盘 DMA，进入维护环境。共享调度、IPC、VM/COW、用户态串口、
Files/Virtio 和独立静态 SDK 已通过 5 次启动、14 项原生检查，
包括在 Apple VZ 复现并修复的[间接分支抢占回归](reports/aarch64_indirect_preemption/README.md)。

`make smoke_boot_work` 对 ARM 和 PC 各使用两份独立构建。直接 EFI、GRUB EFI、
双向回退、拒绝坏输入、返回固件和 PC BIOS 共 44 个用例通过。
`make smoke_boot_delivery` 另测 4 项 BIOS 完整内核和 13 项安装介质行为。
PC 的启动安装使用内置维护 worker 写入受保护目录，启动恢复检查先于安装。
操作见[引导管理](boot_manager.md)与[独立程序示例](e04_loader_sdk.md#在-aarch64-工作盘上运行独立程序)。
[计划对照](plans/aarch64.md) · [工作记录](work_log/102f8278_aarch64_native.md) ·
[构建与串口证据](reports/aarch64_native/README.md)

## 2026-12-27 · XEW Apple Silicon

在 Apple Silicon macOS 上运行 `make run_xew` 进入 AArch64 Xsh。独立 Apple EFI
配置、EL0 Virtio console、Files 工作盘同步和冷启动读回已在 Virtualization.framework
上通过实测。支持 `build/xew exec hello`、文件导入导出和客体同步回执。
`build/xew start` 启动常驻 VM，`build/xew attach` 或 TTY 下的裸 `build/xew` 接入同一代 Xsh。
按 Ctrl-] 断开后可以继续输入半行命令、编辑文件或等待子进程。常驻实例支持暂停与恢复，
`stop` 等待同步回执，`last-exit` 核对最终记录。独占 `build/xew run` 仍须先在 Xsh
执行 `sync`，再按 Ctrl-] 强停。

`make package_xew` 生成 `build/xew_apple_silicon.zip`。解压后可依次执行
`./xew start`、`./xew attach`，断开后执行 `./xew exec hello`、`./xew stop`。
新实例可用 `printf 'hello\n' | ./xew exec -i cat` 传入标准输入，按次和常驻均可用。
输入先读到 EOF，最多 60 KiB。旧工作盘可用 `./xew import xew_guest/user_cat.elf cat` 补装。
512 MiB 工作盘首次实占 2 MiB。[标准输入实测](reports/xew_stdin/README.md)包含 36 组 Apple
回归、8 组独立包检查，以及同一代 VM 的 72 次 60 KiB 往返和旧实例升级回退。

[使用说明](../tools/xew_macos/README.md) · [控制台](reports/xew_apple_vz/README.md) ·
[命令实测](reports/xew_agent/README.md) · [常驻会话](reports/xew_resident/README.md) ·
[独立包](reports/xew_package/README.md) · [常驻终端实测](reports/xew_console/README.md)

## 2026-12-25 · 双目标启动与 virt A1

AArch64 virt 已进入高地址 EL1，真实权限异常、物理页、共享 VM 与 COW 页表自检通过。
同盘 x86-64 与 AArch64 的直接 EFI、GRUB EFI、手动选槽及 CRC 回退通过 16 个客体。
操作见[引导管理](boot_manager.md)，分阶段验收见[移植计划](plans/aarch64.md)、
[引导记录](work_log/11d48d40_dual_boot_manager.md)和[运行时记录](work_log/c8caf44b_aarch64_virt_runtime.md)。

## 2026-12-24 · 开放 PR 组合

初始 29 项 PR 已按依赖整合，MITNC #697 先行合入，其余 28 项由 #698
保留原始提交及作者。MWH 新增容量、信号等待、跨核 TLB 确认、描述符、
UNIX IPC 和共享页；组合保留用户态返回检查。Mobius MU1、ClarkE 软件闭包、
Notes、七补丁终端 Vim、本地用户态移植和性能修复一并进入该组合。

设备 DMA 默认拒绝，受控设备镜像显式选择可信配置；SQLite 新包已重建并
通过重启持久化，真实 DNS 出口、Virtio 存储、终端、PCM、桌面及包恢复客体
通过。最终单核/四核 MWH 与 Linux 组合 CI 的精确 head 及结果见 #698 检查。
来源、修复、实际资格及未重跑范围见
[整合记录](work_log/843da2ca_open_pr_merge_20261224.md) 和
[证据目录](reports/open_pr_merge_20261224/README.md)。

## 2026-12-08 · 开放 PR 安全修复整合

十一项安全修复（#616–#626）已合入，覆盖发行输入与权限、
固定 GHCR 摘要、包目录写授权、DHCP NAK、PCM/Pumpkin 准入、PCI 归属、设备页预算
及跨核 PIO 撤权。Linux 组合 host 通过；组合镜像通过七项真实 PCM、十一种包恢复
及四核普通进程回收。#614 的默认 DMA profile 仍待迁移既有设备入口，MWH后续进展见下节。
[整合记录与失败范围](work_log/9977a7d9_open_pr_security_review_20261208.md)

## MWH · Linux 应用兼容起步

初版设计已通过 #549 合入，参考档为4 vCPU / 8 GiB / 40 GiB。F10已冻结官方
微信4.1.13.29并完成未登录Xvfb/D-Bus角色峰值及12秒syscall采样（#563/#564）；
主客户端实测66线程超过原64线程目标，完整GNOME与登录后闭包仍待验。
F11布局 #556 已合入；sys128单线程静态陷入—代理—恢复实现通过12组客体及100轮回收，
同哈希三个ELF通过Linux对照。本轮F24整合另通过有限4 CPU F11客体，覆盖实际
跨核唤醒、超时与退出回收。F12受控页/TLS扩展 #613 已合入；原生MWH用户态
launcher/broker已通过未修改Ubuntu ld-linux/libc的true、echo及动态VM探针，单核/四核
各7项含拒绝与资源回收，固定QEMU11.1.3 CI通过。F13-A #631按#629契约实现
op11–15的显式多上下文准入、构造/启动/回滚和独立退出；单核23项、四核18项、
两组100轮及动态1/4CPU回归通过，TLS/FPU/栈隔离与资源回收有实际证据。
同进程线程仍按group单CPU执行。Linux进程/信号、完整Linux文件视图、
桌面及微信XOS执行继续F13–F16。
F13-B #634提供原子字操作、比较休眠/有界唤醒和broker阻塞等待；单核32项、四核
25项两次及动态1/4CPU回归通过，35秒等待期间独立实例继续运行并回收。同进程SMP继续后续模块。活远核同伴下的受控单页VM已完成：
四核42次实际owner更新、三种权限/解除缺页、单核36项/四核29项及动态1/4CPU
回归通过，旧规则对照实际返回-7；COW/copyout批量仍保持本地租约。
Linux线程消费者#636接入真实clone/TLS/TID、字等待与正常robust退出；单核/四核
各10项动态组合通过，锁定未修改glibc的mutex/condition/join、超时、mask继承及
owner death有实际阻塞与回收证据，同一pthread ELF的Linux对照及固定QEMU CI通过。
每地址仅一种活动futex命名空间；完整信号、进程和同进程并行仍继续后续模块。
[线程profile与证据](reports/mwh_linux_threads/README.md) ·
[活上下文VM证据](reports/mwh_live_context_vm/README.md) ·
[字等待证据](reports/mwh_context_waits/README.md) ·
[上下文证据](reports/mwh_execution_contexts/README.md) ·
[动态profile](contracts/mwh_dynamic_profile.md) · [F12证据](reports/mwh_f12_dynamic/README.md)
[主线SMP整合](work_log/d16d49c2_f24_f11_mainline_reconcile.md)
[初版设计](plans/mwh_initial_design.md) ·
[角色峰值](work_log/82b14a7c_mwh_f10_roles.md) ·
[syscall轨迹](work_log/e3714b96_mwh_f10_syscalls.md) ·
[执行域契约](contracts/mwh_execution_domain.md) ·
[客体回执](reports/mwh_f11_runtime/README.md)

## F23 · Files 对象容量

Files v2 全局打开描述可独立于进程 FD 与会话句柄配置，范围32–2048；默认仍为FD×4。
系统、native/threading/glibc SDK 与共享GNU profile绑定同一实际容量。FD256、Files288、
descriptions1280在当前实际Files/FatFs host通过满额原子拒绝、别名保留和回收，两项
跨SDK容量审计通过；该新档客体及完整GNU组合未重跑。F26应用卷仍使用独立的64/128池。
[独立description容量](work_log/8c31b5a7_f23_files_description_capacity.md) ·
[容量契约](contracts/resource_capacity.md)

## F22 · VMA 与文件映射

匿名 commit/protect 的续体仅保留物理页和范围，预检与发布共用实时 VMA 区间。
默认配置连续工作区从 15 页降到 9 页，扩展配置同为 9 页。四档宿主容量夹具、
默认与扩展客体、额度与物理压力、零页回收及私有探针的定向检查已通过。
[事务与客体证据](work_log/870c7ee9_f22_vma_transaction_metadata.md)

原生 D1 装载器在 256 个匿名片段全部占满时，通过整段 `unmap` 原子释放
4104 页大映像。旧规则对照到达 4096 页限制，回退分批 decommit 因片段不足失败。
新路径通过同址重用和第二份已映射数据的验证，退出后资源回到基线。
[大映像与旧规则对照](work_log/fb71d934_f22_large_image_unmap.md)

Files op34 从当前会话的已有可读句柄取得独立内容 pin。普通客体验证改名和路径替换
后仍读取原 inode、偏移独立及最后释放恢复截断；Files 容量与近满 FAT16 回归通过。
[内容 pin 回执](work_log/7d219e50_f22_files_retained_pin.md)

sys67 op7 的匿名按需清零通过普通 guest 定向验收。CPU 首触计入驻留，内核从未触页
读入零而不分配物理页，跨页输出事前预留额度。失败保留管道数据。等待 pin、权限、
一级 fork 和 F21 压力回归通过。[按需清零证据](work_log/e235adc7_f22_demand_zero.md)

原生 D1 每份 4101 页 LOAD 在首次访问前只驻留 5 页，延迟 4096 页。旧内核同一
装载器回退为 4101 页立即驻留。两次均复验 4104 页整段回收和同址重用。
[D1 BSS 驻留与回退](work_log/9e08a4d2_f22_native_d1_bss.md)

原生 SDK 可从独立 Files pin 定位读取完整 4 KiB 页，末页补零，出错或 EOF 保留
调用方缓冲区。动态装载缓存使用同一个有界分段读取过程。普通 Xsh 在路径替换后仍
取到原 inode 的整页和末页，Files 容量、近满 FAT16 和 D1 原生装载复验通过。
[整页读取与回收](work_log/fa9212e4_f22_retained_page_source.md)

原生只读文件页由独立进程按 CPU 缺页提供。普通客体八个场景验证逐页驻留、
路径替换、错误源页、冷解除映射、权限、超时和退出。提供者退出后已驻留页仍可
读取，冷页结束为原缺页。各场景结束后物理页、任务、IPC 与 Files 资源回到基线。
[文件缺页与回收](work_log/8e3ca6b9_f22_native_file_pager.md)

同一单线程进程可建立多段原生只读文件映射。两个独立提供者不会串用内容，解除
一段后可复用地址，其余区间继续供页。VMA 记录仍为 32 字节，离线区间归还 IPC
端点并继续计入已驻留页。旧单映射内核对照拒绝第二段后仍能读取和释放第一段。
[多段文件映射验收](work_log/c4dd3a90_f22_multiple_file_pagers.md)

GNU rtld 直接对照中，大型 RW LOAD 首触前驻留由 8196 页降到 4 页，旧内核回退到
立即驻留。正式 GNU 共享解释器的普通客体通过 C 应用在线装入、卸载回收和兼容回归。
[GNU BSS 驻留与回退](work_log/f3c809d1_f22_gnu_rtld_bss.md)

原生 SDK 可以从已有 Files 句柄启动独立页提供者，一次建立至多四段只读映射。
普通客体验证八页缓存的命中与淘汰、路径替换后的文件身份、范围尾页和提供者退出。
退出后物理页、任务、IPC 与 Files 使用量回到基线。
[Files 页缓存与客体验收](work_log/e0637469_f22_file_page_cache_guest.md)

独立页提供者可将同一个不可变 grant 页交给两名消费者。普通客体验证逻辑驻留、
额度、权限与退出回收。诊断镜像中两个映射加 grant 共持有一个物理数据页，复制对照
持有三个，最后一个引用释放后都回到基线。
[只读共享供页验收](work_log/0b144d90_f22_shared_pager_guest.md)

原生私有文件映射支持 CPU 冷页首写，首次写入分离共享 backing。普通客体核对另一
消费者与原文件内容保持一致。64 MiB 客体在仅剩一页时跨两页 copyout 完整回滚，
释放内存后成功重试，管道数据与物理页均按契约回收。
[私有文件页 COW 验收](work_log/3cc93051_f22_private_pager_guest.md)

F22 与 F26 的设计约定覆盖持久文件身份、租约授权、共享页一致性、截断、写回与恢复。
F26 按各自契约实现和验收持久应用卷，F22 继续核验真实动态闭包。
[文件映射及写回契约](contracts/file_mapping_writeback.md)

固定启动 GNU C 闭包的同一 12 MiB 主程序完成立即和按需装载对照。按需文件段在
入口时零驻留，三个相距较远的首触只增加三页。计入 bootstrap 开销，主进程入口
驻留净减约 11.93 MiB。原 inode 的活 pin、改名、截断、提供者撤销及退出回收均通过。
[GNU 文件数据页与生命周期验收](work_log/a9385058_f22_d1_file_data.md)

原生pager消费者现在支持至多8个线程（含主线程及已准备线程），按线程预留供页调用额度。
同页首次成功供页完成该映像/绑定/页的等待者，保留各自期限及完整异常帧。SMP适配的
生产host与一次4 CPU、三worker客体通过，退出后资源精确回收；provider仍单线程。
普通libc、fork映射继承、F26应用卷mmap与共享写回不由本次结果覆盖。
[线程供页与主线组合](work_log/1dde9c17_f22_threaded_pager_consumers.md)

## F21 · 物理内存与压力

[#497](https://github.com/Xiao-John/XylophoneOS/pull/497) 交付碎片化物理页元数据。
1 GiB 和 5 GiB 引导并通过显示和回收验收，5 GiB 客体实际分配到 4 GiB
物理地址。VM2 双轮客体用现有 supervisor trace 区分进程树配额和真实物理
耗尽。额度拒绝时仍有 63920 个全局空闲页。64 MiB 物理组在分配点观测到零，
回滚恢复到 512 页，独立进程在压力期间继续取样，收缩堆后原工作者重试成功。
原有匿名释放在零页时需要连续事务工作区，已实测复现。[内存压力验收](work_log/7c35df8a_f21_vm_pressure.md)

匿名 `decommit` 与 `unmap` 使用进程内游标。两个 64 页场景均从零空闲页恢复到
64 页，独立进程在零页时仍能取样，提交零填充和相邻页保留均通过。物理分配点以
零页作硬压力边界，连续工作区失败单列。客体整机 ECS 峰值仍待采样。
[零页回收验收](work_log/94fb687d_f21_vm_release.md)

文件页缓存遇供页资源不足时，按FIFO成功释放一页后重试，最多处理已有8页，沿用
同一个token与绝对期限。生产host、sanitizer、旧实现负控和锁定对象编译通过；本轮
主线自动合并，未新增真实物理压力客体，不引入全局水位或通用应急池。
[有界缓存压力回收](work_log/f7b078ad_f21_bounded_pager_reclaim.md)

## F20 · 资源容量与只读观测

[ECS 宿主预检 #487](https://github.com/Xiao-John/XylophoneOS/pull/487)、
[构建容量审计 #488](https://github.com/Xiao-John/XylophoneOS/pull/488) 和
[原生 SDK 观测 #489](https://github.com/Xiao-John/XylophoneOS/pull/489) 已合入。
Files、IPC、Net2 与 Mobius 的 Xsh 查询随
[#492](https://github.com/Xiao-John/XylophoneOS/pull/492)、
[#493](https://github.com/Xiao-John/XylophoneOS/pull/493)、
[#494](https://github.com/Xiao-John/XylophoneOS/pull/494) 和
[#495](https://github.com/Xiao-John/XylophoneOS/pull/495) 合入。

在已合并四个模块的主线基线 `3bc70106` 上重新构建并通过同次启动的七阶段验收。
单个 Files 会话的第 257 次 open 按配额返回 full，此时全局描述表仍余 768 项。
IPC 工作者退出后通知、等待集、grant、映射和占用页面精确回收，独立 Net2 客户
仍持有 2 个连接，Mobius 客户仍持有 8 个窗口及 drawable。关闭服务后回到
起始的空闲页、任务和完成项计数，并明确报告可选服务不可用。普通系统和 SDK
的声明容量审计一致。峰值取七个阶段中各服务有效样本的最大值。

本机 QEMU 使用 1 vCPU、512 MiB RAM 和 512 MiB 工作盘。4 vCPU、8 GiB、
40 GiB 是用户的 ECS 参考档，实际 ECS 联合验收与 Ubuntu 22.04 上的
gnome-wechat 资源采样仍待运行。本批F20–F23的独立补齐已整合，后续按
[底座路线](plans/foundation_expansion.md)推进真实消费者与整机组合。
[重现和两次运行证据](work_log/39d20ab8_f20_combined_resources.md)

供页资源拒绝现在区分进程额度、原树预算域、数据/页表物理与分配器失败、页表状态及
共享grant引用等八类原因，记录真实接收者与当前CPU提供者身份。页表失败现场的空闲页
取样保留在回滚之前；错误、token、期限与回滚行为不变。SMP/F22/F23组合的实际host与锁定单对象编译通过，未新增压力客体。
[供页压力诊断](work_log/9a4269e7_f20_pager_pressure_observation.md)

## F01–F09 · 独立 PR 补齐与组合验收

本轮分别通过 [F01 #477](https://github.com/Xiao-John/XylophoneOS/pull/477)、
[F02 #478](https://github.com/Xiao-John/XylophoneOS/pull/478)、
[F03 #482](https://github.com/Xiao-John/XylophoneOS/pull/482)、
[F04 #479](https://github.com/Xiao-John/XylophoneOS/pull/479)、
[F05 #480](https://github.com/Xiao-John/XylophoneOS/pull/480)、
[F06 #481](https://github.com/Xiao-John/XylophoneOS/pull/481)、
[F07 #483](https://github.com/Xiao-John/XylophoneOS/pull/483)、
[F08 #484](https://github.com/Xiao-John/XylophoneOS/pull/484) 与
[F09 #485](https://github.com/Xiao-John/XylophoneOS/pull/485) 交付。

新增保守固件 RAM 图、BIOS EDD 单盘引导与 128 字节固定 Files 来源描述、
动态 ELF 闭包有界读取、真实容量查询、显式 128 线程高地址区、可选 VMA 与
FD 配置，以及块设备几何变化后的失效和重新初始化。安装来源不再需要全部驻留
RAM；保留旧 RAM/光盘路径、默认 FD256、VMA256/512 和旧线程 4／4–32 模式。
Files/FAT 文件长度仍有明确上限；内核仍为 1 MiB ET_EXEC。

修复后的共同执行源为 `49ba054a014c30dd3ad7bb54613c1275c5e83125`，其公开
等价源码为 [79d0be61](https://github.com/Xiao-John/XylophoneOS/commit/79d0be61d13ce3bcd88eb3c598ef4dd7eac61f6e)。
三套重新构建的系统分别为扩展 ATA `8619656f7f2d1091`、扩展 Virtio
`49749d3cc927b568` 和默认 VM 探针 `bea924f488e8396d`。扩展配置为
FD512／匿名 VMA512／其他 VMA1024，默认 VM 探针保留 FD256／VMA256/512。
每套 2524 项源码清单与公开树一致。原生客户端改动影响 SDK 输入，因此静态
GNU SDK 与 terminal adapter 已全新构建；完整核对 411 项输入、1150 项产物，
以及 terminal 的 172 项输入、173 项产物。旧候选 SDK 保留自身身份和范围。

修复版已通过 FD native/GNU 各两次、GNU128 两次及 legacy 两次、VMA 五项、
动态闭包 guest 三项及 host 78 项、VM2/VM3 二十七项和三种块后端十三项／
八次独立启动，并通过同一 ISO 的 1 GiB/5 GiB 高内存、每种内存配置的 23 项
显示检查和精确回收。现代 Virtio 的 40 MiB＋333 字节完整单盘流式链通过全部
六项，runner 实际退出码为 0；原 900 秒安装条件保持不变。六项覆盖 128 字节
来源引用、安装及执行与完整摘要、同盘冷启动、安装写入前拒绝坏源、约 3 TiB
稀疏盘上大于 4 GiB 的真实 ELF 偏移，以及进入内核前拒绝非法 u64 段边界。
各模块原始源码、
失败和成功结果保持独立绑定；64 进程满额与 native128 guard/cancel 的早先
验收不改称本次组合新运行。

首次组合源 `259b4b96` 的现代 Virtio 安装在原 900 秒门槛超时，失败报告和
原始摘要绑定保留于 [首次组合证据](reports/foundation_combined_first_20261129/README.md)。
修复将 3800 字节消费窗口调整为读写两侧均能容纳的整扇区 3584 字节窗口，
避免每个完整窗口额外的 2 字节读取；实际 40 MiB＋333 字节 host 普通及 UBSan
检查通过，guest 大小、断言与原超时不变。[第二候选](reports/foundation_combined_second_20261129/README.md)的串口进一步记录
`bundle-write error=-8`：原生 Files 客户端的无截止时间路径仍有 8192 次轮询上限。
只读离线核对确认目标文件已完整发布且摘要一致，但不能替代未运行的冷启动与
负控，原 guest 继续记录失败。当前客户端已使用既有认证回复等待及无限哨兵，
保持同一请求直到回复；有限截止时间规则不变，真实错误后封存会话且不重发。
35 项原生客户端、GNU 63 项／Files-FatFs 16 组及 18 组实际内核等待代码 host
回归和相应 sanitizer 均通过。第二候选 VMA 的一次启动前串口半行解析失败及
同输入重跑也保留；当前候选 VMA 首次运行通过全部五项。

第三候选的首个流式执行会话中断，未留下最终 runner 报告、串口或退出码；
已有文件及其摘要独立保留，既不记为通过，也不推断为客体超时或内核故障。
后续完整重跑使用相同源码、相同系统产物及原大小、断言和超时条件。

[联合验收、重现入口与完整边界](work_log/863376d1_foundation_combined_integration.md) ·
[联合目标证据](reports/foundation_combined_20261129/README.md) ·
[源码与历史证据审计](reports/foundation_source_audit_20261129/README.md) ·
[最终源码与产物身份](reports/foundation_combined_20261129/public_source_mapping.json)

冻结源审计中的 19 个本轮报告目录、352 个清单叶文件全部匹配；对照主线已有的
384 个报告目录逐字节不变。修复差异独立审计另核对三套构建共 7572 项源码，
首次组合五个目录的 275 个叶文件，以及第二候选的 253 个叶文件与持久化改名
前后清单。全库检查保留涉及 12 个
目录的相同 19 条历史格式错误，不能据此写成全库通过。额外组合报告采用各自
的新清单，修复版所有叶文件统一由一个平铺清单索引，公开前另行核验。
UEFI、重定位/KASLR、实际云或物理硬件、SMP、NVMe/IOMMU、掉电原子性和
完整动态 GNU 组合仍未由这些结果覆盖，也不授予新的 Release 资格。

## 2026-11-29 · F01 固件内存图保守规范化

[PR #477](https://github.com/Xiao-John/XylophoneOS/pull/477) 为三条 BIOS 引导路径
统一处理乱序、重叠与稀疏固件 RAM 图，保留区域优先，畸形输入及容量溢出停止引导。
95 项生产 real-mode 例和 allocator/direct-map UBSan 通过；同一新构建 ISO 的
1 GiB、5 GiB 客体验收通过，包含物理 4 GiB 页面、显示恢复及精确资源回收。
[实现与边界](work_log/b9ba6441_f01_firmware_map.md) ·
[独立整机证据](reports/f01_memory_integration_20261129/README.md)。
UEFI、实际云实例、物理硬件及 SMP 未由这些结果覆盖。

## 2026-11-29 · xypm 的 GHCR 发版与频道发现

CI 从锁定输入重建并发布 jq、Lua、lz4、zstd 的 `r5` 到各自的 Public GHCR 仓库。
四包在候选镜像按名安装和断网冷启动通过。频道提升后，提升前构建的同一 ISO 运行
`xypm --install zstd` 安装 `1.5.7-r5`，并通过冷启动数据库和摘要核对。整合
`f2e51629` 的 IPC/Net2 更新后重新构建，通过同一版本的独立客体复跑。
[发版手册](releases/xypm_ghcr_release.md) ·
[CI 与主线复跑证据](reports/xypm_ghcr_ci_release_20261129/README.md)

## 2026-11-29 · xypm 发布交接加固

[PR #475](https://github.com/Xiao-John/XylophoneOS/pull/475) 将发布拆为 candidate、
stage、qualify、promote、smoke 五个角色；写权限阶段只静态核验和发布数据，
构建及客体运行由只读阶段承担。交接核对独立 Artifact 身份、源码、完整 SDK、
包回执、catalog 和系统产物，客体运行前后复核相同输入。

宿主交接、严格隔离、跨 runner 无执行占位资产和公开路径 CI 已通过。真实候选构建、
原 SDK 恢复校验及四包离线生命周期也通过；各项结果保留其实际执行身份，见
[工作记录](work_log/44489e9e_authenticated_xypm_ghcr_release_handoff.md)。
只读 PR gate 的离线子集不能作为生产发布资格；五角色公开发布和原 stable ISO
smoke 须由对应流程独立验收，作者既有发版与重放记录保留原范围。

## 2026-11-29 · Daybreak 七项安全修复验收完成

[PR #471](https://github.com/Xiao-John/XylophoneOS/pull/471)、
[#472](https://github.com/Xiao-John/XylophoneOS/pull/472)、
[#473](https://github.com/Xiao-John/XylophoneOS/pull/473) 与
[#470](https://github.com/Xiao-John/XylophoneOS/pull/470) 覆盖宿主 SDK 独立信任与隔离、
固定来源和有界归档、发布权限交接、明确桌面准入、hello 回收，以及 IPC 接收同意、
完成回执和持有者本地释放。新 IPC 能力显式查询，旧跨进程调用方须迁移接收许可。

定向宿主与严格实际隔离 CI 通过；跨 runner 交接使用无执行占位资产单独验收。
真实 Interactium、Pumpkin 独立启动流程、Aurora 静态 launcher，以及 IPC 委托、
生命周期和持有者释放子集通过。匹配新静态 glibc SDK 的 Net2 子集通过实际 TCP、
配额恢复、并发关闭、VMA 释放与窗口恢复检查。旧证据保留原执行身份。

完整 Qt/Mobius UI、动态 PT_INTERP 控制组合、WebKit 上游重建与客体、SMP、物理
硬件和新 Release 不由本轮结果推导。实现与验证边界见
[安全修复主题记录](history/security.md)。

## 2026-11-29 · F01–F09 底层扩充验收完成

[PR #469](https://github.com/Xiao-John/XylophoneOS/pull/469) 将固件 RAM bank 管理、动态
引导载荷与静态 ELF reader、统一 VMA、按需任务/FD 对象表和用户态 Virtio block
整合到匹配的 kernel、Files 与 SDK。物理地址预算为 64 GiB；默认 64 进程、256
全局线程、256 FD，线程 profile 保留 legacy 4 和显式 4–32。独立资源预算继续生效。

最终运行源码 `86537d8c9555dd1901fe2ca9056b9a2d1106696a` 通过 15 项引导检查、1G/5G
内存与显示、实际 18 进程/49 线程及 48 独立文件/FD255、27 次 grant 释放、VM2 的
9 项和 VM3 的 3 项生命周期检查。ATA、Virtio modern 与 transitional-modern 分别
通过写/sync、独立冷启动和离线 8193 字节核对。每份结果绑定自身配置、系统和 SDK。
本轮 18 个证据目录完整性检查通过；全库清单检查仍有与主线相同的 19 条历史格式
错误，相关 156 文件已逐项证明未变，详细记录见整合验收。

内核仍是 1 MiB ET_EXEC，BIOS 载荷仍驻留 RAM，兼容虚拟地址窗口保留；动态闭包
bootstrap/controller 仍有独立 128 KiB 预算。硬件、SMP、完整扩容 glibc/pthread 和
新 Release 资格不由本轮结果推导。旧冻结发行与历史报告保持原范围。

[整合结果、失败与重现入口](work_log/4fa47c5e_foundation_integration_acceptance.md) ·
[资源容量](contracts/resource_capacity.md) · [VMA](contracts/virtual_memory_areas.md) ·
[流式引导](contracts/boot_streaming.md) · [块后端](contracts/block_backend.md)

## 2026-11-28 · xypm 公开 GHCR 下载入口已合入

[#467](https://github.com/Xiao-John/XylophoneOS/pull/467) 已合入主线
`5f6b7867811d40aea6bc07834ca087911870d6a7`。宿主与原生 glibc xypm 可按
不可变 OCI 清单摘要取得单个公开 XPK，在完整 HTTPS、长度、摘要和 profile
校验后发布缓存，再独立执行维护安装。原有 P1-D 认证发行命令保留。

已公开的客体证据覆盖固定 IPv4 与 CA 快照下的下载、安装、查询及停机数据库
回读；私有仓库、自动 DNS、物理断电和认证发行客体回归仍未验。该资格不扩大
P0 prerelease 的发行范围。[接入与使用](plans/xypm_ghcr.md) ·
[原验收记录](reports/xypm_ghcr_guest_20261128/README.md) ·
[合并交接](work_log/5f6b7867_ghcr_merge_checkpoint.md)

## 2026-11-28 · 三项 Issue 与 P1-B/C/D/E 已合入

[#124](https://github.com/Xiao-John/XylophoneOS/issues/124)、
[#125](https://github.com/Xiao-John/XylophoneOS/issues/125)、
[#133](https://github.com/Xiao-John/XylophoneOS/issues/133) 的修复已分别随
[#438](https://github.com/Xiao-John/XylophoneOS/pull/438)、
[#441](https://github.com/Xiao-John/XylophoneOS/pull/441)、
[#440](https://github.com/Xiao-John/XylophoneOS/pull/440)、
[#439](https://github.com/Xiao-John/XylophoneOS/pull/439) 合入，三个 Issue 均已关闭。

P1-B 的六维进程树累计预算、资源归属和可观测 Files 不确定结果隔离已随
[#443](https://github.com/Xiao-John/XylophoneOS/pull/443) 合入；27 项真实客体
检查、46 项普通及 ASan/UBSan host 检查以及 E 基线上的 9 项集成客体检查均通过。
P1-E 的应用私有数据授权与数据/安装 metadata 原子恢复已随
[#442](https://github.com/Xiao-John/XylophoneOS/pull/442) 合入，14 次新 VM
启动覆盖正常提交、确定拒绝、已提交/未提交的未知结果及冷启动恢复。

P1-C 的持久 catalog、代际恢复与后代撤销已随
[#454](https://github.com/Xiao-John/XylophoneOS/pull/454) 合入。冻结生产组合通过
23 次实际启动，覆盖同 PID exec、GNU posix_spawn 父／子／孙在撤销前可用、
撤销后拒绝及 provider 故障；独立 Linux UID provider 另通过 12 项功能与
3 项启动时序检查。新的 native 镜像又通过初次激活和三代 live revoke 两场
兼容验收，原 23 场的源码、产物与报告身份均保留。

P1-D 的官方签名元数据、依赖闭包检查、不可变 staging 和应用启动已随
[#457](https://github.com/Xiao-John/XylophoneOS/pull/457) 合入。原组合的
8 次启动包含 15 次安装器运行及 8 次 GNU 应用运行，覆盖正常安装、升级、
签名／新鲜度／回退／依赖拒绝和 staging 中断。基于 C 已合入主线的新 native
镜像另通过正式仓库安装、升级及旧签名回退拒绝三次启动；两组报告与交付包
保持各自真实构建身份，没有重新签名或把旧 GNU runtime 标成重建产物。

P1-F 的完整 WebCore/Qt 页面及隔离生命周期仍在构建和验收，尚未关闭。
已有实际启动失败清理、TLS 与字体后端的组件证据；完整 DOM/CSS 绘制、Qt
显示及连续导航／取消／渲染故障的组合验收完成后才更新 F 状态。P0 glibc
preview-3 prerelease 保留其独立发行资格，不自动包含后续 P1 构建。

[P1-B 记录](work_log/fe6b306b_p1_b_cumulative_process_budgets_and_observable_f.md) ·
[P1-C 记录](work_log/d7afe98c_p1c_catalog_authority.md) ·
[C 主线兼容](work_log/6f637e1c_p1c_main_integration.md) ·
[P1-D 记录](work_log/7f23b8e4_p1_d_authenticated_distribution.md) ·
[D 主线兼容](work_log/d9389a24_p1d_main_integration.md) ·
[P1-E 记录](work_log/4368aa56_p1e_application_persistence.md)

## 2026-11-28 · P0 发行闭环

本轮新复跑的 L1/L2、R2/R3、N1–N4、打包 SDK pipe 与原生组合验收已经通过各自
独立 PR 合入。R1 最终静态发行组合已完成 17 个程序的独立逐字节重链、替换 libc
后的真实 QEMU 客体运行、原生 GNU 工具组合、升级中断恢复及冻结 newlib 往返。
新版 glibc host SDK 已以 `xos-sdk-glibc-preview-3` prerelease 公开，原归档
重新解包后的 C/C++ 客体和全部五个公开下载资产均已核验。R1 完整归档及校验文件
也已公开上传并重新下载，外层摘要、22/19 项校验表及 20 项冻结清单全部通过。
本轮 P0 的公开交付关口已完成。[最终发布回执](releases/p0_glibc_preview_3_delivery.json)

原生最终候选 `7c8c59058be0b5f1` 通过 79 项常规检查、10 项许可材料检查与 ABI
核对；L1/L2 的 33 项启动、12 组 IPC 模式、3 轮 deadline 和 45 项 stdio 检查
分别保留其回执。R2/R3 公开 GNU 动态启动与 N1–N4 网络结果也绑定各自实际镜像、
SDK、源码和配置，不能将这些独立 profile 合称为默认安装组合。

[本轮 P0 清单与 P1 边界](plans/p0_completion.md) ·
[原生组合证据](reports/p0_integration_final_20261128/README.md) ·
[R1 最终发行证据](reports/p0_release_final_20261128/README.md) ·
[glibc host SDK 使用说明](releases/glibc_host_sdk.md)

该 P0 发行资格不自动覆盖后续进程树预算、持久代际、在线动态库装卸、额外 pipe、
安装态网络组合、物理网卡/断电、完整 WebCore 和多窗口；P1 能力以本页对应条目为准。旧稳定发行、Qt 独立
profile 和冻结 newlib 资料保留各自身份。

## 2026-11-28 · P1-A 只读观测与提案回放

[#434](https://github.com/Xiao-John/XylophoneOS/pull/434) 已合入有界 sys90 状态源、按
PID/镜像代次授权的普通用户态 endpoint，以及六类 observation 和独立 proposal
schema。普通客体 21 组、静态 Net2 3 轮、真实 loaded trust 45 项和 IPC 生命周期
4 组通过，102 份实际记录重复回放一致。提案不授予执行权限，接口不执行写入；
runtime catalog 仍局部易失，trust 记录选定的已加载 store，不改变既有 TLS stream。
P0 交付单列于上方闭环记录；本节各项源码、SDK、镜像和配置身份保留原绑定。
[P1-A 记录](work_log/63c043b9_p1_a_observation.md)

## 2026-11-27 · 前阶段上下文

2026-11-27 · 下一阶段里程碑。主线已合入可显式选择的 glibc C/C++ 应用 SDK、
原生 xypm 客体维护、Qt Quick 软件渲染及外部应用工具包、Mobius glibc 会话和
工作盘迁移。Pumpkin 开发配置已验跨重启登录、持久多账户和独立资源 broker。
Pumpkin 的持久身份已在显式镜像中启动并收回真实 Mobius 桌面。ClarkE 已验受控
HTTPS、JavaScriptCore 静态 shell、真实 HTML 分词和 Skia 软件栅格。`d7c56292`
已合入 glibc dash 命令替换、GNU rtld 首线程 TLS、可搬移 Qt Quick 工具包和 glibc
stock 安装及应用组合。签名 C/C++ 候选 `3bbbf73984b95c20` 通过冷装、重启和卸载，
同盘应用组合两次启动均覆盖命令替换。普通镜像的 79 项、10 项许可材料和 ABI 通过。
主线 `6bd530bf` 随后纳入 ClarkE 的 FAT 字体流修复，以及 Pumpkin 正在使用的 Mobius
会话的管理员撤销。前者实测应用从 FAT 加载字形并恢复资源，后者通过 8 项桌面和
13 项无桌面检查。Pumpkin 首次账户发放、完整 WebCore 页面和 SDK 默认切换继续按各自门验收。
`bbf38ffb` 记录冻结 newlib 的三次冷启动回退。原发行盘在 glibc 运行期间完整摘要保持一致，
回退后原 ELF 和用户数据可读回。[冻结回退](work_log/4ffa226d_glibc_stock_fork_frozen_rollback.md)

主线 `645ba017` 已复验应用 SDK 的 v2 安装配置。独立普通预设及候选系统各通过
79 项常规客体检查、10 项许可材料检查和 ABI 核对。候选安装验证五项、空盘安装 13 个
工具、重启和卸载保留用户数据均通过。随后主线合入 Qt Quick v2 的断网接收及双
Shell 验收，和发行安装组件的对应源码包。整套发行资产的同源验收继续按发行门推进。
[安装候选组合](work_log/645ba017_next_stage_glibc_v2_installer.md) ·
[Qt Quick v2](work_log/659b4dc2_qt_quick_unified_v2.md) ·
[组件源码](work_log/9c747f60_glibc_v2_component_sources.md)
冻结 v2 候选的原归档、补充源码与 xypm 复链包已通过十份资产的离线校验。
[发行资产暂存](work_log/cc50f79b_glibc_v2_distribution_supplements.md)
主线 `960fce43` 的 v2 发行候选从对应归档重开。包生命周期四项与
原生 GNU 工具 20 项通过，接收方 SDK 可在仓库外构建和打包 C/C++。
发行盘 IDNA 升级实测通过中断恢复和冷启重试。同一系统的冻结 newlib 回退
通过三次冷启。整套静态程序的替换材料仍待补齐。
[发行组合](work_log/960fce43_glibc_v2_current_release.md) ·
[冻结回退](work_log/960fce43_glibc_v2_frozen_newlib_roundtrip.md)
同一候选的外层暂存现可纳入 glibc 2.44 上游源码，已重开 11 项资产并离线验签。
[上游源码暂存](work_log/960fce43_glibc_release_upstream_source.md)
Dash 已由离线接收方逐字节重链。同一安装盘的替换版返回预期的 `$$`，两版均
运行外部 ELF 并回收资源。Dash 对应对象和配方已加入同候选暂存，12 项资产核对通过。
[Dash 重链接](work_log/960fce43_glibc_v2_dash_relink.md) ·
[归档暂存](work_log/960fce43_glibc_v2_dash_material_delivery.md)
日用 XPK 的 13 个程序已逐字节复链，同一盘上通过替换对照。日用程序归档随
同版候选完成暂存。GNU Make 已从两种 Shell 通过客体替换，xypm 也在同版
安装器和普通介质复跑。CPython 也已逐字节复链并通过替换版客体。该候选的 17 个
glibc 静态程序均已完成对应替换验收，外层留存档案校验覆盖 15 项。
[日用程序重链接](work_log/960fce43_glibc_v2_daily_relink.md) ·
[日用程序暂存](work_log/960fce43_glibc_v2_daily_material_delivery.md) ·
[GNU Make 暂存与 xypm](work_log/960fce43_glibc_v2_gnu_make_material_delivery.md) ·
[CPython 暂存](work_log/960fce43_glibc_v2_cpython_material_delivery.md)
[当前普通组合复验](work_log/515a2e65_next_stage_combined.md)
[网络组合复验](work_log/3d21f4e4_next_stage_network_replay.md)
[复验记录](work_log/1c7f9abb_next_stage_mainline_replay.md)
[本阶段计划](plans/next_stage.md) · [上阶段整合记录](work_log/efc3a5ff_xos_integration_campaign.md)

Qt Quick 外部示例已用普通 xypm 离线工作盘完成原包安装、重编库替换和原包回退。
三次冷启渲染相同画面，回退保留替换后新增的用户文件。
[接收者安装验证](work_log/4d6f124f_qt_quick_receiver_install.md)
同版 Mobius Widgets v2 套件已完整构建并由独立接收方打包。真实客体通过安装、
升级、卸载后重装的三次冷启，覆盖两种 Shell、会话、渲染、用户数据与资源回收。
同修订 XPK 已在两个路径逐字节复现。接收方还用实际修改的 QtGui 归档重链桌面，
普通客体两次冷启证实桌面执行了替换代码。对应源码材料与 Curvive 分发授权仍待关闭。
[Mobius Widgets v2](work_log/74efcc27_mobius_widgets_v2.md) ·
[单修订 XPK](work_log/af0f64ef_mobius_v2_xpk.md) ·
[QtGui 替换](work_log/05dfb2b9_mobius_qt_v2.md)

glibc 原生共享固定闭包已在公开 `dlopen`、`dlmopen` 和 `dlclose` 入口拒绝运行期装卸。
四组客体分别覆盖原样、修复、普通 C 启动和启动依赖缺 pin，资源均已回收。
`515a2e65` 的普通配置另通过 79 项客体、10 项许可材料和 ABI 核对。
[固定闭包实测](work_log/glibc_d2_fixed_runtime_loading_policy.md) ·
[普通组合](work_log/515a2e65_next_stage_combined.md)

主线 `d3da83dd` 已合入 ClarkE 的组件栈、完整 WebCore 软件归档、glibc 固定闭包
工作线程和可移植 GCC Seed。独立普通候选 `91b139f2cb7b0408` 通过 79 项客体检查、
10 项许可材料检查、ABI 登记核对及 4 项 Dash 安装器检查。共享工作线程通过 6 次
冷启，运行期公开装卸仍会拒绝。Linux arm64 新建的 GCC Seed 在冻结 glibc 盘的
独立副本通过 18 项客体验收。ClarkE 全页仍需补齐平台入口并通过静态链接、DOM、
CSS 与绘制验收。[收口记录](work_log/d3da83dd_branch_closeout.md)

Pumpkin 的显式 Linux 配置已接入独立 UID 的代际提供者，实测首户签发、重启认证和
只回退客体盘时拒绝。硬件代际与物理启动仍待验收。
[独立提供者部署](work_log/f1d2a697_pumpkin_provider_deployment.md)
同域安装已具备由两个独立角色执行的持久镜像维护工具。ext4 和真实 QEMU 已验
错配拒绝、换版、提交新代际和回切。宿主已验进程中断恢复；物理断电及自动部署
待验。[持久镜像维护](work_log/c4c7bf97_pumpkin_durable_image_maintenance.md)
普通部署登录也可通过已封存的继承描述符提交现有钱包。双 UID 客体通过 22 项检查，
包括可信部署配置、错误密钥和跨 UID 拒绝，以及 QEMU 的描述符隔离。开发配置的
原文件登录亦通过回归。[封存凭据](work_log/pumpkin_sealed_credential_input.md)

按 [Discipline](Discipline.md) 在合并、发行或里程碑更新。过程与证据见
[work_log](work_log/) 和 [history](history/)，设计原则见
[xos_plan.md 第一部分](xos_plan.md#第一部分设计原则)。本线活记忆写工作区根的
`STATE_L.md`（不入 Git）。

## 基线

- **本轮26个现有PR按依赖顺序整合**（2026-12-06，最后一项为#609），包含F24–F27
  与F20–F23的#606–#609。主线保留F11/F28/F29，历史证据继续绑定各自受测树，
  不把逐模块通过写成整机全矩阵资格。[顺序、修正与边界](work_log/fcc0659a_f20_f27_ordered_mainline_integration.md)

- **F28/F29 本批 18 个 PR 已合入 main**（2026-12-06，整合提交 c7476271）；两阶段
  分别保留各自源码、SDK、镜像与实测绑定，既有发行资格不变。
  [合并与范围记录](work_log/f3ff3247_f28_f29_ordered_mainline_integration_and_remaini.md)

- **0.0.2-1103 已发布**（2026-11-04，tag `v0.0.2-1103` → `071330f3`）：
  build `8356e45af316fc93`，release_smoke **11/11**，license_audit **0 open**，
  含 **Qt 静态资产**（用户指令）。[回执](releases/release_0_0_2_1103.json)、
  [发行说明](releases/0.0.2-1103.md)、[playbook](releases/playbook.md)。
  0.0.1-1026 仍可下载（历史）。流程脚本：`scripts/release_pipeline.sh`。
- 宪法 xos_plan v1.8：C02/C23 修订为正式支持 x86-64 与 AArch64 双目标 ISA，并将 UEFI
  确立为双架构统一引导方向（保留既有 BIOS 基线直至 UEFI 替代验收完成）；既有 C28–C31 保持。
- ABI 有 79 个已分配 syscall（`docs_consistency` 实测）。sys67 匿名 VM 已实现，
  涵盖 VM1/VM2 和恢复后的 VM3 限定客体场景，完整资格待验。sys112 支撑用户态
  VirtIO-Net 纵切。sys20 wait-any、sys35 当前线程 TLS 和 sys51 有界退出清理
  均按各自契约和受测阶段登记。[ABI 登记](contracts/abi_registry.md)

## 各线状态（一句话，细节见 work_log）

| 线 | 状态 | 记录 |
|---|---|---|
| P1-A 观测与提案 | 有界只读 endpoint、六类实际来源及离线提案验证已验；无执行授权、模型依赖或自动重试 | [本次交付](work_log/63c043b9_p1_a_observation.md)、[接口契约](contracts/observation_service.md) |
| 应用故障包 FB0–FB2 | 受限通过；FB3/FB4、断电安全、全局收集未验 | [0080](work_log/0080_fb0_fault_bundle.md)、[0081](work_log/0081_fb1_fb2_fault_bundle.md) |
| 时钟/IRQ 统一（C29） | #33 已合，统一时基落地 | [0112](work_log/0112_clock_irq_split.md) |
| F24 / SMP | 已实现最多4 CPU与进程并行，TLB/VM/设备退休屏障进入主线；有限F11及线程供页组合通过。完整混跑、尾延迟与入口持有CPU失效隔离仍待补。 | [SMP契约](contracts/smp_foundation.md)、[F11整合](work_log/d16d49c2_f24_f11_mainline_reconcile.md) |
| F25 / 混合等待 | 原生IPC、timer、notification、设备IRQ与leased FD适配已交付，terminal等待/关闭生命周期已接入；GNU FD客体与libc完整支持矩阵保持原边界。 | [等待契约](contracts/unified_readiness_f25.md)、[适配器](contracts/mixed_wait_adapters.md) |
| F26 / 原生应用卷 | 认证Files会话、持久身份、稀疏64位偏移、COW页树及恢复已交付；3MiB单核冷挂载在600秒观察窗内通过，未声称性能修复。 | [应用卷服务](contracts/application_files_service.md)、[冷挂载](work_log/8a302ca9_f26_3mib_native_cold_mount.md) |
| F27 / 现代存储 | 用户态Virtio/NVMe、4Kn应用卷、显式reset/reopen与有限VT-d隔离已交付；设备仍持有映射或DMA时保留身份和预算，4Kn FAT/物理硬件另验。 | [块后端](contracts/block_backend.md)、[设备退休](work_log/8beec5a1_f24_f27_device_retirement_ownership.md) |
| F28 / VirtIO-Net / Net2 | TCP/UDP、固定双栈、进程树额度与链路恢复已交付，最终 native 客体四项检查通过，覆盖其他树继续前进和精确回收。 | [阶段交付 #593](https://github.com/Xiao-John/XylophoneOS/pull/593)、[结果与边界](work_log/fad56d07_f28_source_bound_multi_tree_and_link_recovery_gu.md)、[v2 契约](contracts/net_service_v2.md) |
| DNS/DHCP（P0-N3） | N3 的显式 DHCP/ACD profile 已通过 8 个真实对端场景及重启、续租、到期、NAK 和冲突恢复；DNS 与连接授权分离。默认安装网络组合另验。 | [N3 公开证据](reports/p0_n3_final_20261128/README.md)、[DHCP 契约](contracts/dhcp_service_profile.md) |
| ClarkE 浏览器 | glibc Widgets 安装包已验证受控 TLS 1.3、HTML/CSS/图像及不受信任 CA 拒绝。原生 TLS 客体读取的已验证叶证书与实际对端一致。真实 JavaScriptCore 静态 shell 已合入，锁定的 Test262 同步子集通过 16 次执行。WebCore 本地页面与 Qt 视口已在客体绘制，本地异步往返已验，生产网络和分进程隔离待验。 | [安装包 HTTPS](work_log/7e05f732_clarke_installed_https.md)、[TLS 叶证书](work_log/514a40f2_clarke_verified_peer_leaf.md)、[JSC 客体](work_log/3eba7c25_clarke_jsc_guest.md)、[Test262 子集](work_log/aca430b2_clarke_test262_guest.md) |
| Mobius 系统 UI | 正式入口和 glibc Qt Widgets 会话已合入。统一 glibc SDK v1 套件通过独立接收、静态复链、双入口和 XPK 升级回退。原 newlib 桌面的旧入口仍可恢复。已实测常驻 Widgets、多窗和整套回退。v2 套件和 Curvive 分发许可继续验收。 | [v1 Widgets 套件](work_log/2d4bde25_mobius_unified_widgets.md)、[旧版工作盘与回退](work_log/f38242fd_mobius_glibc_xpk_lifecycle.md) |
| F29 / 图形与 PCM 底座 | 共享窗口、合成、输入与用户态 PCM 基础已交付，真实 native GCC 后台构建共存及窗口、输入、音频独立回收八项客体检查通过。 | [阶段交付 #588](https://github.com/Xiao-John/XylophoneOS/pull/588)、[结果与边界](work_log/9a7ac1a9_f29_shared_graphics_guest_qualification.md) |
| Pumpkin | 身份核心、原生 IPC、私有存储区和受信客户端已合入。开发配置通过跨重启多账户登录、具名资源 FAT 导入、独立 broker 授权、注销、单账户吊销和旧盘拒绝。生产代际及凭据交付继续验收。 | [持久登录和 broker](work_log/7ce64487_pumpkin_durable_account_resource_login.md)、[FAT 导入](work_log/a64d215d_pumpkin_fat_import_integrated.md)、[多账户 PR #272](https://github.com/Xiao-John/XylophoneOS/pull/272) |
| Aurora UI v2 SDK | #29 已合（含 C30 改名与评审修复） | [0102](work_log/0102_aurora_ui_v2_sdk.md)、[0112](work_log/0112_aurora_c30_rename_and_fixes.md) |
| Semantic Broker / 时间语义 / G3 复核 | #30/#31/#32 已合（勘查与限定模型） | [0108](work_log/0108_semantic_pipe_probe.md)、[0109](work_log/0109_temporal_semantics.md)、[0110](work_log/0110_aurora_g3_review.md) |
| 现代应用兼容 Phase 1 | 已合，探针级；完整浏览器/Core/HTTPS 未通过 | [0085](work_log/0085_modern_app_compatibility_phase1.md) |
| Pillow 静态成像 | 核心受限通过；线程 BLOCKED（`_malloc_r` vector14 未解） | [0088](work_log/0088_cpython_static_pillow.md) |
| PX4-A 匿名 VM | sys67、续体、公开映射子集及 fork/exec 生命周期已实现，VM3 恢复后有定向客体记录。SDK 完整资格仍为 `implemented_unqualified`。 | [VM3 恢复记录](work_log/58b24599_vm3_lifecycle_sdk.md)、[VM2](work_log/588667af_vm2_full_qualification.md) |
| 终端 / ncursesw W1 | 冻结基线 #66 通过 15 项终端交接和 12 项 ncursesw 子集。主线 `f9d6384d` 的显式 glibc SDK 通过原 W1 locale、24×80 重入和宽屏交互。 | [冻结基线](work_log/0187_w1_final_acceptance.md)、[glibc 主线复跑](work_log/77b48ecc_runtime_acceptance_checkpoint.md#glibc-sdk-与-ncursesw-串口组合) |
| 许可两叶（D7） | #67/#68 逐成员映射和分发材料保留。#169 修正 SPDX 与材料摘要，本阶段登记 0 open、1 deferred、7 N/A。 | [0188](work_log/0188_d7_license_two_leaves.md)、[0189](work_log/0189_d7_license_full_closure.md)、[登记](../licenses/open_items.json)、[整合修正](work_log/7a8d4aa9_integration_license_materials.md) |
| SSG 批次 / Aurora Dock | 2026-11-04 批次合入 #45（Dock 图标）、#40（SSG consumers 派生证据）、#44→#49（Browser/Notes SSG 栈）和 #50（P3B 双 Provider、C30 改名及全量 manifest）。 | [Dock](work_log/0190_aurora_midnight_dock.md)、[双 Provider](work_log/0196_ssg_p3b_dual_provider.md) |
| 日常工具 / UTF-8 / 游戏 | 各自有既有整合记录，游戏线沿用该批的交付范围。 | [0069](work_log/0069_daily_utilities.md)、[0068](work_log/0068_utf8_filenames.md)、[Open Adventure](work_log/0066_open_adventure_package.md) |

## 当前能力与证据（慢变量）

| 面 | 实际状态 | 证据入口/边界 |
|---|---|---|
| 发行 | **0.0.2-1103 已发布**（含 Qt 资产；smoke 11/11、audit 0 open）；1026 历史可下载 | [回执](releases/release_0_0_2_1103.json)、[playbook](releases/playbook.md) |
| 核心/工具链 | E01–E08受限功能；原生GCC/G++开发已验，post5 P1仍partial | [E01–E07](history/e01_e07.md)、[E08](e08.md)；系统重建/自举未验（D6） |
| 线程 | T0–T2、T3-PY与PY2专项已有证据 | [线程资格](reports/threading_20261025/qualification.json)；Qt QThread受限实测，SMP未验 |
| Shell / 终端 | dash C1–C3受限通过，xsh保留默认；终端服务交接与 ncursesw 宽字符客体验收通过 | [C3资格](reports/dash_c3_20261026/qualification.json)，build2f7160b7d6633ee6；无完整信号/作业控制；[0187](work_log/0187_w1_final_acceptance.md) |
| 显示/ISO | sys65/66 在 buildef83c9fc92217380 重验 G02 19组通过 | [当前报告](reports/qt_e16_qualified_20261028/g02/report.json)、[显示历史](history/boot_display.md)；QtGui/QPA 单全屏 raster 已验 |
| CPython | PY0–PY2/T3-PY、A1–A3、B1–B4 有原 profile 专项证据。统一 glibc SDK 的静态核心已验证实际 stock 安装、重启、旧包拒绝及卸载保留数据。静态 zlib 通过 gzip、压缩 ZIP/导入与卸载。可选静态 `_hashlib` 在普通 CLI 客体验证 OpenSSL 已知向量。发行 IDNA 组合、`_hashlib` 安装包及 `_ssl` 各自验收。 | [用户态摘要](history/userland.md)、[统一 SDK 实测](work_log/4d321863_glibc_cpython_unified_stock.md)、[zlib 实测](work_log/9739fdaa_glibc_cpython_zlib.md)、[OpenSSL hashlib](work_log/c1c3d3d7_cpython_static_openssl_hashlib.md) |
| OpenSSL | 统一 glibc SDK 的 OpenSSL 3.5.9 静态归档已通过普通离线客体的 SHA-256、熵、TLS 1.3 内存通道和主机名校验。WebCore WebCrypto、CPython `_ssl` 及网络 TLS 独立验收。 | [构建与实测](work_log/e832a3fc_openssl_static_glibc_foundation.md) |
| 网络 / glibc | N1/N2/N4 既有资格保持；F28 增加 glibc 并发连接、连接式 UDP 与双栈 endpoint，实际 lwIP IPv4/IPv6 TCP/UDP 有宿主证据，最终树隔离和链路组合通过 native 客体。 | [F28 范围](work_log/fad56d07_f28_source_bound_multi_tree_and_link_recovery_gu.md)、[N1](reports/p0_n1_final_20261128/README.md)、[N2](reports/p0_n2_final_20261128/README.md)、[N4](reports/p0_n4_final_20261128/README.md)；新 GNU libc/IPv6 客体组合与默认安装另验，固定 IPv6 配置及主动连接边界见 [Net2 契约](contracts/net_service_v2.md)。 |
| PCM | 用户态四会话混音、48 kHz 双声道 S16LE 输出及独立回收已验，后台构建共存有实际设备消费记录。 | [PCM 契约](contracts/pcm_service_v1.md)、[同版客体](work_log/9a7ac1a9_f29_shared_graphics_guest_qualification.md)；当前按 PID 接纳，无重采样或采集，本轮记录欠载，不授予持续无欠载、物理声卡或实时延迟资格。 |
| 统一 glibc v2 候选 | R1 最终候选已完成包生命周期、原生 GNU C/C++/Make/Python、升级中断恢复、17 个静态程序重链与替换客体，冻结 newlib 往返通过 4 次冷启。公开资产状态见最终交付回执。 | [R1 证据](reports/p0_release_final_20261128/README.md)、[工作记录](work_log/90c2ce10_p0_r1_final_distribution.md) |
| xypm | P2 与 glibc C++ 客体安装、升级、卸载、重启和恢复已有实验 profile 证据，冻结 newlib 入口已复验。P3 离线仓库、锁和重启回读已合入。同 glibc profile 已验证历史 P2 重放升级至 P3、冷启和中断恢复，旧 newlib 盘复制品拒绝跨 profile 升级后仍能由 P2 正常读取。 | [glibc 事务](work_log/24df429a_xypm_glibc_guest_transactions.md)、[P2](work_log/0066_xypm_p2_validation.md)、[P3](work_log/7c2de8a4_xypm_p3_preview_guest.md)、[跨版本](work_log/3ce98ac7_glibc_g4_xypm_p2_p3.md) |
| glibc | 静态 C/C++ SDK 与 9 类公开 GNU 动态启动用例已通过；R2 代际激活、旧 pin、失败保留、撤销和回滚已验。动态资格是批准的启动闭包；在线 dlopen/dlmopen/dlclose、动态 fork→exec 迁移仍拒绝或另验。 | [公开运行时](reports/p0_public_runtime_closure_20261128/README.md)、[代际生命周期](reports/p0_generation_closure_20261128/README.md) |
| SDK 过渡 | `xos-sdk-glibc-preview-3` 已公开，默认静态 C/C++ kit；从原成品重新解包后的真实客体、五资产公开下载和 R1 显式 kit 构建/包 profile 核验均通过。R1 套件与新 host SDK 的默认 profile 独立，冻结 newlib 不混用。 | [host SDK](releases/glibc_host_sdk.md)、[SDK profile 契约](contracts/xypm_sdk_profiles.md)、[R1 记录](work_log/90c2ce10_p0_r1_final_distribution.md) |
| 审计/整合 | A01–A04修复与PR3兼容已交付PR4 | [整合摘要](history/delivery_audit.md)，组合build76a2e4380f64fb2e，7定向组通过；非旧全量重验 |
| POSIX/Qt | 静态 QtQml 通过脚本、绑定、回收和 VM 配额负向检查。Quick 软件渲染及输入在两种 Shell 通过。独立工具包构建的外部应用已在 Mobius 与 ClarkE 共存的工作盘上验证文本、退出和资源回收。 | [QtQml](work_log/d8bd3467_qt_e18_target_qml_and_vm.md)、[Quick](work_log/13a6b397_qt_e19_quick_through_legacy_dash.md)、[同盘组合](work_log/dcbbd42a_desktop_products_combined_guest.md) |
| 许可 | 材料检查通过；newlib 1053/1053、GCC 运行库 397/407 成员映射、GNU Seed 分发审查、Qt 静态分发审查与收口材料（文本/§4d0/补丁标注）已交付 | [许可证管理](licensing.md)、[0188](work_log/0188_d7_license_two_leaves.md)、[0189](work_log/0189_d7_license_full_closure.md)；均为映射/材料审查，**非法务意见**，Qt 静态交付物已按 B4/B5 门槛随 0.0.2-1103 分发（非法务意见） |

每项资格绑定各自冻结的源码、SDK、镜像和配置。逐成员许可范围按各自审查记录追溯。

## 正在进行

| 负责线 | 范围 |
| --- | --- |
| XEW Apple Silicon | `codex/xew_apple_silicon` 维护 Apple VZ profile、EL0 控制台与宿主通道、Swift 命令、独立包和专项验收。常驻 Xsh、交还、有限标准输入和 SDK 示例已完成。见 [1937c3ce](work_log/1937c3ce_xew_resident_xsh_console_attachment.md) 与 [3303a41e](work_log/3303a41e_xew_bounded_stdin_for_native_commands.md)。 |
| F20/F31 整机观测 | ECS参考档联合峰值、交互尾延迟、XOS内重建与新产物启动；既有局部客体不替代整机结果。 |
| F22 文件映射 | 线程化provider、fork继承映射、F26应用卷mmap与共享可写映射/持久写回，按真实消费者继续。 |
| F23 对象组合 | 已完成的Files/IPC/FD模块保持独立证据；按下游实际瓶颈推进跨服务容量组合，新1280 description档尚无客体资格。 |
| F24–F27 剩余边界 | 多核混跑/尾延迟与入口失效隔离、GNU混合等待客体、应用卷容量/恢复组合、设备故障和物理硬件分别推进。 |
| 总协调 | 本轮 P0 模块已合并，glibc SDK prerelease 与 R1 公开资产均完成下载核验；维护交付回执及下一轮计划、产品标识、公共 ABI 与 profile 边界。 |
| P1-A 系统底座 | #434 已交付有界只读观察、普通客户端、proposal 和离线重放的限定资格；接入普通消费者，持久写入依赖 P1-B 与相关 P1-C/E 的授权、预算和恢复契约。 |
| 运行库 | GNU rtld 独立堆、首线程 TLS 与文件状态交接，范围为 glibc sysdeps 和 D1 私有 loader。另行推进 glibc dash 命令替换与 stock 安装，覆盖 shell、候选构建和应用组合。 |
| Qt 与浏览器 | Qt Quick v2 已验断网接收与双 Shell，推进 Mobius v2 Widgets 和 Curvive 分发材料。ClarkE [本地 WebCore 页面与 Qt 视口](work_log/5d30c5cc_clarke_webcore_offline_page_and_qt_viewport.md)通过。推进网络提供者与 WebKit2 隔离。[ClarkE 升级计划](plans/clarke_modern_browser_upgrade.md)。 |
| 身份 | Pumpkin 私有客户端、监督器与操作者工具负责在线撤销及 Mobius 会话回收。生产凭据、独立代际来源和长期资源归属继续验收。 |

[阶段计划](plans/next_stage.md)

## 下一步

- 分解桌面装载器读盘与校验耗时，复测不同负载下的轮询成本。MWH 复验并发负载下的四核 TLB
  等待尾延迟，保留[首次超时与严格复测](work_log/f8063f9d_primary_bios_runtime_and_pinned_qemu_regression.md)。
- ClarkE 推进网络提供者。F31 继续在 XOS 内构建剩余 19 个 C++ 单元，
  核对链接产物并用新内核组盘启动。
- 后续构建及复验以已核实的 SDK/R1 发布回执选择输入；保持两者 profile、源材料和
  冻结 newlib 回退的明确对应，不替换历史资格。
- 在 P1-A 只读接口上接入普通消费者；持久写入先完成 P1-B 与相关 P1-C/E 的
  显式授权、预算、恢复及结果未知契约。[P1 路线](plans/p0_completion.md)
- 按 [P1 表](plans/p0_completion.md#updated-p1-table-next-round-delivery-and-acceptance)
  推进权限预算、持久代际及应用所需组合；各项单独 PR、实际验收。
- F20–F23 本批补齐完成；继续真实ECS观测、消费者压力回收、文件共享写回及跨服务
  容量组合。F24–F27的剩余功能与资格边界见本轮整合记录，不重复已完成模块。
- F28/F29 基础闭环完成；后续按消费者需求扩展网络配置、服务端接口和音频能力，
  并完善 PCM 进程树公平性与持续播放质量；整机压力、交互时延和新产物启动由 F31 承接。
- 物理设备、浏览器网络与系统重建/自举继续各自计划。本轮静态 SDK
  发布不代表 full POSIX、任意动态装卸或这些产品已经完成。
- 按 Discipline → 本页 → 宪法 → 专项契约/登记接手，构建目录独占，公开证据绑定
  实际源码和产物，失败与未运行项继续保留。

## 历史快照补记

- 2026-11-04 的发行快照记录了 Qt B4 打包 25/25 和 B5 `PASS_WITH_LIMITS`，商业路径 N/A。
  当时 #51 按指示暂缓，记录有 9 处冲突、请求修改及 13 份缺 manifest 的报告。
  早期内核 VirtIO-Net RC #20 的拆分要求和段 1a 登记见
  [设备授权记录](work_log/0170_device_authorization_step1a.md)。
- 当时 D7 第一次阶段登记为 3 open、3 deferred、2 N/A，发行在正式收口后执行。
  [D7 记录](work_log/0189_d7_license_full_closure.md) · [发行工作记录](work_log/0204_release_publish.md)
- 线程时钟修复的原分支记录三项 review 修正及宿主 wrapper 通过，当时客体未运行。
  [原始记录](work_log/7bc4cfb8_threaded_clock_error_returns.md)
- 2026-11-13 的虚拟 `/dev` 审查记录包含 staging 拒绝、稳定身份和 null 写入边界。
  宿主验证通过，当时客体未运行。[原始记录](work_log/61f0c353_dev_null_review.md)

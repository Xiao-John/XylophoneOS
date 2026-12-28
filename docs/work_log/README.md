<!-- coderabbit-ai-generated:v1 -->

<!-- coderabbit-ai-generated-section:v1:d2130c0cb77dd0098ba12904619db74012afb8aad81f429fdaa22178e6985e11 -->

# work_log 编号索引

驱动管理器：[b312f6fd 设计](b312f6fd_driver_manager.md) · [249a3b3f Xsh 网络与 PCM 生命周期](249a3b3f_driver_manager_m1_xsh_pcm.md) · [8b64dd81 PCI 启动清单与自动匹配](8b64dd81_driver_inventory_m2.md)。

F25 接口契约：[4f25a9e1 — 统一就绪、取消和背压设计](4f25a9e1_f25_readiness_contract.md)。

F09 存储后端记录：[f03281e5 — Files block backend and user-space modern Virtio storage](f03281e5_foundation_block_storage.md)。

新增记录：[2c4b8ec3 — 网络纵切复核与 lwIP](2c4b8ec3_lwip.md)、
[615bd706 — 文件元数据 M0](615bd706_metadata_m0.md)、
[ebd84ab1 — system/popen/pclose](ebd84ab1_system_popen.md)、
[404fe6a0 — 文件服务 /dev/null](404fe6a0_dev_null.md)、
[0397b23e — libc 时间与文件元数据符号](0397b23e_libc.md)、
[179cb2fc — 端口规范与校验器](179cb2fc.md)、
[0203 — 发版 D 步打包与 release_smoke 11/11](0203_release_packaging.md)、
[0204 — 0.0.2-1103 发布与 playbook](0204_release_publish.md)、
[0205 — SSG P4A 只读订阅](0205_ssg_p4a_read_only_subscription.md)、
[0206 — P4A-R1 Release 兼容性复验](0206_ssg_p4a_release_compatibility_r1.md)、
[0218 — SL3：xos-diag 普通调用与深度包装器退役](0218_sl3_diag_tools.md)。

历史存在重复编号（同号多份，主题不同）；本索引消歧可追溯性。编号唯一性规则：
**0149 之后仍发生过同号占号（见下表 0144 及以后各组），因此"自 0149 起全局唯一"
的旧表述不实；现行规则为自 0188 起编号全局唯一，新工作记录不得复用任何已有编号**
（已占用编号以目录内文件名为准，主题后缀即消歧）。

重复编号实测（2026-11-03 按目录盘点，29 组；2026-11-01 曾登记 12 组，其余为
当时漏登或其后新增）：

| 编号 | 记录 |
|---|---|
| 0062 | `0062_microkernel_principles.md` / `0062_qt_e15_preflight.md` |
| 0063 | `0063_input_edit_design.md` / `0063_qt_e15_continuation.md` |
| 0064 | `0064_input_edit_first_stage.md` / `0064_qt_e15_qualification.md` |
| 0065 | `0065_qt_e15_lifecycle_recheck.md` / `0065_terminal_editor_selection.md` |
| 0066 | `0066_input_edit_local_snapshot.md` / `0066_open_adventure_package.md` / `0066_qt_e16_qualification.md` / `0066_xypm_p2_validation.md` |
| 0069 | `0069_all_worktree_local_commit.md` / `0069_daily_utilities.md` |
| 0073 | `0073_ncursesw_design.md` / `0073_xypm_p2_remote_integration.md` |
| 0081 | `0081_fb1_fb2_fault_bundle.md` / `0081_virtio_gpu_2d_qualification.md` |
| 0082 | `0082_network_device_abi_claim.md` / `0082_shell_launch_plan.md` / `0082_utf8_sdk_candidate.md` |
| 0083 | `0083_aurora_browser_offline.md` / `0083_w1_queue_and_thread_build.md` |
| 0085 | `0085_modern_app_compatibility_phase1.md` / `0085_w1_uart_overrun.md` |
| 0086 | `0086_modern2_network_handoff.md` / `0086_newlib_utf8_surrogates.md` / `0086_principle_amendment_driver_timebase.md` |
| 0087 | `0087_modern2_px4a_design.md` / `0087_ncurses_strict_sdk_probe.md` |
| 0088 | `0088_cpython_static_pillow.md` / `0088_kernel_driver_c28_debt_register.md` / `0088_ncurses_source_material.md` |
| 0090 | `0090_modern2_runtime_probes.md` / `0090_wait_acceptance_harness.md` |
| 0112 | `0112_aurora_c30_rename_and_fixes.md` / `0112_clock_irq_split.md` |
| 0144 | `0144_ncurses_guest_probe.md` / `0144_webengine_port_plan_and_c31.md` |
| 0145 | `0145_c30_rename_b1.md` / `0145_terminal_readable_wait.md` |
| 0146 | `0146_c6_guest_requalification.md` / `0146_shell_application_handoff.md` |
| 0147 | `0147_c1_requalification_verification.md` / `0147_ncurses_locale_coverage.md` |
| 0148 | `0148_c2_c3_debts_and_localpilot_rules.md` / `0148_terminal_service_recovery.md` |
| 0149 | `0149_issue37_evidence_hygiene.md` / `0149_issue37_serial_recovery.json` / `0149_terminal_handoff_and_fault.md` |
| 0154 | `0154_c4_pivot_c5_rework_evidence_contract.md` / `0154_terminal_access_probes.md` |
| 0155 | `0155_issue37_verifier_followup.md` / `0155_ncurses_main_reconciliation.md` |
| 0156 | `0156_issue37_guest_review_gate.md` / `0156_xsh_terminal_fault_admission.md` |
| 0157 | `0157_exec_channel_preservation.md` / `0157_issue37_full_migration.md` |
| 0168 | `0168_terminal_child_protocol_isolation.md` / `0168_threading_build_jobs.md` |
| 0169 | `0169_device_authorization_a2_registration.md` / `0169_terminal_fork_service_failure.md` |
| 0170 | `0170_device_authorization_step1a.md` / `0170_ncurses_subset_delivery.md` |

本索引不改变任何历史记录内容与文件名，仅登记编号归属；历史上曾有"晚合入方改号"
方案，因会牵动被冻结清单的哈希级联而按"老人老办法"否决，过程见
[0154](0154_c4_pivot_c5_rework_evidence_contract.md)。

<!-- /coderabbit-ai-generated:v1 -->

## 新占号登记（自 0156 起）

新工作记录取号后在此登记一行，编号全局唯一、不得复用：

| 编号 | 记录 | 说明 |
|---|---|---|
| 0156 | `0156_issue37_guest_review_gate.md` | Issue #37 客体证据复核守门（PR #59，2026-11-01 占号；同号另一份见上表） |
| 0157 | `0157_issue37_full_migration.md` | Issue #37 历史路径全量脱敏迁移（PR，2026-11-01 占号，原 0150 改号；同号另一份见上表） |
| 0158 | `0158_terminal_exec_handoff.md` | 单线程终端 exec 交接（2026-11-03 入库） |
| 0159 | `0159_channel_wait_many.md` | 通用多通道等待基础（2026-11-03 入库） |
| 0160 | `0160_w1_w2_execution_plan.md` | W1–W2 缺口核对与执行顺序（2026-11-03 入库） |
| 0161 | `0161_channel_wait_many_close.md` | 多通道等待中的对端关闭探针（2026-11-03 入库） |
| 0162 | `0162_channel_fork_pair.md` | fork 子进程的通道对派生（2026-11-03 入库） |
| 0163 | `0163_channel_fork_provenance.md` | fork 通道来源核验（2026-11-03 入库） |
| 0164 | `0164_terminal_fork_admission_plan.md` | 终端子会话登记与接收方案（2026-11-03 入库） |
| 0165 | `0165_terminal_fork_admission.md` | 试行终端 fork 子会话登记（2026-11-03 入库） |
| 0166 | `0166_terminal_libc_fork.md` | 单线程 libc 的终端 fork 交接（2026-11-03 入库） |
| 0167 | `0167_ncurses_guest_coverage.md` | ncursesw 分片输入与窗口边界探针（2026-11-03 入库） |
| 0168 | `0168_threading_build_jobs.md` | Threading build 并行度（2026-11-01 入库；同号另一份见上表） |
| 0169 | `0169_device_authorization_a2_registration.md` | 设备授权原语 A2 登记（2026-11-01 占号；同号另一份见上表） |
| 0170 | `0170_device_authorization_step1a.md` | 设备授权实施段 1a（2026-11-01 占号；同号另一份见上表） |
| 0171 | `0171_authorized_pio_boundaries.md` | COM1 授权后的 PIO 边界探针（2026-11-03 入库） |
| 0172 | `0172_w1_w2_main_reconciliation.md` | W1–W2 与主线设备授权登记整合（2026-11-03 入库） |
| 0173 | `0173_authorized_irq_wait.md` | 授权 IRQ 空队列与关闭探针（2026-11-03 入库） |
| 0174 | `0174_terminal_width_alignment.md` | 终端字符宽度对齐探查及验证计划（2026-11-02） |
| 0175 | `0175_ncurses_member_provenance.md` | ncursesw 目标归档成员来源筛查（2026-11-02） |
| 0176 | `0176_terminfo_lineage.md` | xterm terminfo 来源链与交付说明（2026-11-02） |
| 0177 | `0177_terminal_capacity_repetition.md` | 终端 fork 容量回滚重复验证（2026-11-02） |
| 0178 | `0178_channel_single_wait_close.md` | 单通道等待中的对端关闭（2026-11-02） |
| 0179 | `0179_screen_host_probe.md` | GNU Screen 宿主终端探针（2026-11-03） |
| 0180 | `0180_ncurses_invalid_input.md` | ncurses 宽字符非法输入及恢复（2026-11-03） |
| 0181 | `0181_terminfo_missing_recovery.md` | 缺失 xterm 数据与恢复（2026-11-03） |
| 0182 | `0182_combining_input.md` | 组合字符输入探针（2026-11-03） |
| 0183 | `0183_screen_evidence_freeze.md` | 宿主终端证据进入受限交付（2026-11-03） |
| 0184 | `0184_terminal_contract_reconciliation.md` | 终端契约与客体证据对齐（2026-11-03） |
| 0185 | `0185_terminal_select_contract.md` | 单终端 select 的直接客体检查（2026-11-03） |
| 0186 | `0186_terminal_input_flush_guest.md` | 已排队输入的清空与新输入（2026-11-03） |
| 0187 | `0187_w1_final_acceptance.md` | W1/ncurses 最终验收（组合源码重建 + 全量客体门槛，PR #66，2026-11-03） |
| 0188 | `0188_d7_license_two_leaves.md` | D7 许可两叶 + 发版前小更改与 README/版本更新（2026-11-03 占号） |
| 0189 | `0189_d7_license_full_closure.md` | D7 许可面收口（Qt 文本/§4d0 材料/补丁标注、GCC 运行库映射、发版中止）（2026-11-03 占号） |
| 0190 | [Midnight Dock refinement](0190_aurora_midnight_dock.md) | Dock guest qualification (PR #45) |
| 0191 | `0191_browser_ssg_fragments.md` | Browser SSG fragment integrity（PR #44） |
| 0192 | `0192_ssg_p1_cross_process.md` | SSG-P1 cross-process prototype（PR #46） |
| 0193 | `0193_ssg_p2_diagnostic.md` | SSG-P2 Browser diagnostic（PR #47） |
| 0194 | `0194_ssg_notes_range_review.md` | Notes range review（PR #48） |
| 0195 | `0195_ssg_p2f_structure_oracle.md` | SSG P2F structure Oracle（PR #49） |
| 0196 | `0196_ssg_p3b_dual_provider.md` | SSG P3B 双 Provider 聚合与隔离（PR #50） |
| 0197 | `0197_ssg_p3c_engine_neutral_watch.md` | SSG P3C engine-neutral watch（PR #51） |
| 0198 | `0198_tech_debt_c30_c7_c4.md` | 技术债清偿：file_client 改名、C7 去重、C4 放掉 |
| 0199 | `0199_gnu_notice_gfdl.md` | GNU NOTICE/GFDL 组件登记与客体许可装盘（关闭 gnu_notice_coverage_gaps） |
| 0200 | `0200_gcc_member_manual_rulings.md` | GCC 运行库 10 未映射成员人工裁定（关闭 gcc_runtime_member_mapping_unresolved） |
| 0201 | `0201_qt_text_coverage.md` | Qt 262 成员文本覆盖核对（关闭 qt_license_text_member_coverage） |
| 0202 | `0202_release_prep_ab.md` | 发版前置 A/B：清障构建 + Qt 打包核验与安全审查 |
| 0203 | `0203_release_packaging.md` | 0.0.2-1103 打包：cpython/daily/idna/make/xypm 装配与 release_smoke 11/11 |
| 0204 | `0204_release_publish.md` | 0.0.2-1103 发布（tag/release/回执）+ playbook + release_pipeline.sh |
| 0205 | `0205_ssg_p4a_read_only_subscription.md` | SSG P4A 真实跨进程只读订阅、双 Pipe ACK、来源状态与 QEMU 验收（2026-11-04） |
| 0206 | `0206_ssg_p4a_release_compatibility_r1.md` | P4A-R1 官方发行资产、SDK/Qt 兼容性、真实 QEMU 与提前 EOF 复验（2026-11-05） |
| 0207 | `0207_du4_bundle_foundation.md` | DU4 前期：XOSBND1 契约/生成器/客体识别 |
| 0208 | `0208_sl0_shell_launch_contract.md` | SL0：双 Shell 启动/权限继承契约与双轨兼容表冻结 |
| 0209 | `0209_xypm_sdk_host_backend.md` | XYPm SDK host backend 随包、缓存移出 SDK、profile 哈希稳定与 release smoke 门 |
| 0210 | `0210_xypm_profile_alignment.md` | XYPm b2 profile 对齐；local profile 对发行盘明确拒绝 |
| 0211 | `0211_cpp_link_clock_harness.md` | C++ 链接误判、guest `_times` 修复、串口驱动 partial flush、盲测技术债 |
| 0212 | `0212_file_service_found_bug_fixes.md` | 文件服务 found_bug 15 项修复：逻辑偏移、零填充、rename 替换、路径解析、spawn 动作、transfer 授权 |
| 0213 | `0213_second_bug_hunt_fixes.md` | 第二轮 bug-hunting：spawnp/路径 255 字符边界、JSON INT64_MIN、diskio 64 位回绕、erase_last 注释 |
| 0214 | `0214_bundle_installer_hardening.md` | 第三轮 bug-hunting：XOSBND1 填充/类型/名称校验、客体安装器魔法与目标摘要、host 工具缓存加固 |
| 0215 | `0215_s2_bug_hunt_fixes.md` | Season-2：安装预检/marker 身份/幂等 ensure、rename 恢复、readdir 点项、ISO/缓存加固 |
| 0216 | `0216_interactium_review_fixes.md` / `0216_s3_contest_report_fixes.md` | 两份同号：Interactium 评审修复（文档宿主路径、帧暂存、断连通道回收）与 Season-3 报告修复（大小写 rename、写失败回滚与恢复、bundle 名称区、脚本边界）；由 #90 与 #94 并行合入造成，按主题后缀消歧 |
| 0216 | `0216_sl1_create_authority.md` | SL1：can_create/sys_process_authority(87) 与客体探针 7/7 |
| 0217 | `0217_vm1_anonymous_reservations.md` | VM1：稀疏匿名保留与解除的独立客体资格 |
| 0217 | `0217_sl2_shell接入.md` | SL2：xsh/dash 继承创建权，去名称特判，探针 4/4 |
| 0218 | `0218_vm2_foundation.md` | VM2：有界续体与等待 pin 的基底 |
| 0218 | `0218_sl3_diag_tools.md` | SL3：xos-diag 裸调用 8/8、深度包装器移除；Make 因 seed 缺失 not_run |
| 0219 | `0219_webengine_m0_preliminary_audit.md` | WebKit M0 前期审计：本地地基事实、待测面与未验收声明 |
| 0220 | `0220_audio_output_au0.md` | Audio output AU0：PC Speaker 到 QEMU WAV 勘查 |
| 0221 | `0221_audio_output_au1.md` | Audio output AU1：受限扬声器 PIO 租约与强制静音（客体验收待工具链） |
| 0222 | `0222_audio_output_au2.md` | Audio output AU2：用户态单音服务、旋律命令与服务恢复（客体验收待工具链） |
| 38f2c931 | `38f2c931_ipc_ip1_abi_reference_model.md` | IPC IP1：syscall 88 ABI 登记与 host-only 参考模型（SDK unsupported） |
| 49364f6e | `49364f6e_ipc_ip2_synchronous_endpoints_and_rpc.md` | IPC IP2：sys88 endpoint 与同步 RPC 慢路径实现（后由 PR #111 三轮 guest qualification） |
| 8c39b047 | `8c39b047_ipc_ip3_notification_and_wait_set_abi_registrati.md` | IPC IP3：notification/wait-set 实现及可复用 guest race/resource 验收脚本（PR #111 三轮验收通过） |
| 6cade46a | [`6cade46a_ipc_ip4_bulk_grant_shared_mapping_lifecycle.md`](6cade46a_ipc_ip4_bulk_grant_shared_mapping_lifecycle.md) | IPC IP4：bulk grant 共享映射、授权、撤销、生命周期及 owner guest 验收脚本（bulk_grant feature 保持关闭） |
| d923f231 | `d923f231_ipc_ip5_short_message_fastpath_and_guest_latency.md` | IPC IP5：短消息直接切换、handle 索引、批量复制、guest latency probe；同步开放已验收的 IP2/IP3 四个位 |
| 59ae1469 | `59ae1469_utf_8_m2_filename_boundary_probe.md` | UTF-8 M2：非 BMP 文件名、255 字节路径边界、长目录项分页 guest 探针（客体验收未运行） |
| b8f02808 | `b8f02808_comprehensive_audit.md` | 2026-11-12 全仓审计：57 项修复/待办处理、逐文件覆盖、24 题 bug-hunt 索引与未验收边界 |

| 14a518fa | `14a518fa_audit_followthrough_runtime_build_gui.md` | 审计后续：源补丁、CPU/Python 时间、31 图形 runner、构建来源与候选流程 |
| 6bd8c261 | `6bd8c261_vm_cow_runtime_cpu_accounting.md` | COW 事务写出、父子生命周期、普通 fork 与真实 CPU 记账 |
| b8e04c2a | `b8e04c2a_posix_file_identity.md` | 文件/目录 identity、延迟删除、cwd 继承与 loader 错误域 |
| 9e72a804 | `9e72a804_ssg_deadlines_lifecycle_review.md` | SSG 绝对期限修复；D13/D14/Pillow 历史根因仍未定位 |
| 07374f76 | `07374f76_ipc_device_network_runtime.md` | 上游 IP4 ABI 对齐、设备授权与用户态 VirtIO-net 原始帧服务 |

| c274a9e1 | `c274a9e1_native_development_gates.md` | 显式工具回执、真实多 TU C/C++ Make 工程与 14 组双 shell SL3/SL4 矩阵 |
| 0c4c263f | [0c4c263f_glibc_g3_static_threads.md](0c4c263f_glibc_g3_static_threads.md) | glibc G3-T：私有同步、TID 属性生命周期及实际公共 API 探针 |
| efc3a5ff | [efc3a5ff_xos_integration_campaign.md](efc3a5ff_xos_integration_campaign.md) | 整合阶段合并、候选资格和最终主线复验入口 |
| 062b26e7 | [062b26e7_f24_smp_foundation_contract.md](062b26e7_f24_smp_foundation_contract.md) | F24 x86-64 SMP 基础契约前置（docs-only；无 ABI/代码，2026-12-03） |
| 4d04ef05 | `4d04ef05_xew_apple_virtualization_interface_design.md` | XEW Apple Virtualization.framework 宿主与 AArch64 guest 接口设计及 M0 配置验证 |
| 4a867c2e | `4a867c2e_xew_virtio_socket_command_channel.md` | XEW 真实 Virtio socket 命令、Files 交换、进程结果与关闭回执 |
| dc4c79c9 | `dc4c79c9_xew_resident_command_sessions.md` | XEW 常驻命令实例、暂停恢复、停机记录、同盘用时与崩溃后重启 |
| 611bd0f3 | `611bd0f3_xew_relocatable_apple_silicon_bundle.md` | XEW Apple Silicon 独立包、稀疏盘还原、解压后编译和冷启动读回 |
| 1937c3ce | `1937c3ce_xew_resident_xsh_console_attachment.md` | XEW 常驻 Xsh 接入、编辑器重连、子进程交还与升级读回 |
| 8b40de17 | [8b40de17_xew_virtio_balloon.md](8b40de17_xew_virtio_balloon.md) | XEW Virtio balloon、在线内存调节与宿主物理记账 |
| d5f4c19b | [d5f4c19b_xew_memory_pressure.md](d5f4c19b_xew_memory_pressure.md) | XEW 借页选择、宿主脏页和内存压力响应 |
| 7c240f86 | [7c240f86_xew_adaptive_resources_and_parallel_threads.md](7c240f86_xew_adaptive_resources_and_parallel_threads.md) | XEW 资源配置、同进程线程并行、空闲暂停与内存释放 |
| cadf8421 | `cadf8421_xew_apple_silicon_smp.md` | XEW Apple Silicon 多核启动、进程调度与内存配置 |
| ccabcbf0 | `ccabcbf0_xew_command_latency.md` | XEW 命令和终端延迟、有限重试与 Apple VZ 交叉实测 |
| 3303a41e | `3303a41e_xew_bounded_stdin_for_native_commands.md` | XEW 有界命令标准输入、三路管道、独立 SDK 示例与升级回退 |
| 908fa10a | `908fa10a_files_host_fixture_target_selection.md` | 双架构 Files 宿主夹具的 ELF 目标、存储回归与 Linux CI |
| 6b608a78 | `6b608a78_aarch64_el0_indirect_branch_preemption.md` | AArch64 间接分支抢占时的 EL0 返回校验与 Apple、virt 实测 |
| 8da74a9e | `8da74a9e_xew_apple_silicon_native_console_and_storage.md` | XEW Apple Silicon 原生 Xsh、EL0 控制台、SDK 和工作盘实测 |
| fb3781a9 | `fb3781a9_xew_apple_virtualization_runtime_m0.md` | XEW Apple Virtualization.framework 最小 VM runtime 与真实启动探针 |

音频记录在 #96 合入时由 0217–0219 改为 0220–0222：0217/0218 已被 VM1/VM2 占用，
0219 已由 WebEngine M0 审计占用。新记录自 **0223** 起继续唯一，不得复用 0216–0222。

## 编号方案（2026-11-10 起）：标题种子编号，顺序号停用

顺序占号在并行线之间反复冲突（0216 即 #90/#94 并行撞号）。自本规则起**新 worklog
不再占顺序号**，改用以标题为种子的 8 位十六进制伪随机编号：

```bash
python3 scripts/work_log_id.py "标题"           # 输出 id / 文件名 / 引用格式
python3 scripts/work_log_id.py "标题" --create   # 落草稿文件（自带冲突检查）
```

- 算法 `sha256(归一化标题)[:8]`；生成时对照**目录内已有文件名首段**（含全部旧顺序号）
  查重，冲突自动加盐重哈希，绝不覆盖已有文件。
- 文件名为 `<8位id>_<slug>.md`（标题无 ASCII 词时为 `<8位id>.md`）；正文与引用处
  使用完整 8 位 id。
- **存量顺序编号与其引用格式一律不动**；引用旧记录仍按 `0216`、`0222` 等现有标准。
- 上文"自 0188 起全局唯一 / 自 0223 起继续唯一"仅陈述当时的顺序号规则；新记录
  以本节为准。

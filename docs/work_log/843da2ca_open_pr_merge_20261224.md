# 开放 PR 组合整合与验收

2026-12-24。用户授权处理并安全合并全部开放 PR，包含草稿。
初始主线 `22301a2676c9bc7e30abc271a975bcd82928a157`。
MITNC #697 先行合入；其余按真实提交依赖保留原作者及合并历史，
在单工作树合成后补齐配置、源锁与许可登记并统一验收。

## 初始来源

| PR | 分支 | 初始 head |
| --- | --- | --- |
| #614 | `codex-security/arp_ac7ee6e58c992deb766e592dc6684529` | `910d0c16c9d706c5108fb329f97dc43c6f3af490` |
| #640 | `codex-security/arp_2dc4b8b83a3cffaa7147e4175b2c3816` | `1373608043899dee9a6cdfdbf2110a9cebcdffef` |
| #641 | `codex-security/arp_4c772935ee303e9d1ae662d550948fe7` | `249f3dba1ca67f2821dc9adcccf770c867556b16` |
| #642 | `codex/mobius_mu1_runtime` | `1975ad5af33f1cadf6ab16ff4feb5c9c207a4970` |
| #650 | `codex/mwh_pthread_capacity` | `8ddf9985f178161eb1663e2872109d061645abad` |
| #651 | `codex/opt_mobius_staging_20261212` | `bdaff5a23ddc01478c00679e61985cc2f1e76f2e` |
| #652 | `codex/opt_files_handles_20261212` | `087edc9647c6a64ec5112fe241f4f1873cc22f12` |
| #653 | `codex/opt_application_reads_20261212` | `f6198d2aa7648de2a712e31314ef3c77b70731e6` |
| #654 | `codex/opt_page_accounting_20261212` | `2b1f322781a06d1840d8bca85a0093bc187f454c` |
| #655 | `codex/opt_boot_modules_20261212` | `0552cd0f499c1210ecca7a4a9f2e87aeae4918b4` |
| #656 | `codex/mwh_signal_wait` | `133c1885b74ee4ce8994e09460dccca474ba6a12` |
| #657 | `codex/userland_ports_20261212` | `a249e2e17b038a72640f063f4e79d25635a5426f` |
| #658 | `codex/opt_virtio_block_dma_20261213` | `520043882b545d5b8bd719d02e68391636b4c06f` |
| #659 | `codex/opt_utf8_erase_20261213` | `ef61fcc8f2d03d47f0bc0e71d41bf0648f7f6219` |
| #660 | `codex/opt_sha256_blocks_20261213` | `14e4fc338db10b78f562728df59ad9bef8351e6f` |
| #661 | `codex/opt_sparse_disk_copy_20261213` | `d1924f6e01ae3cb72cddc65bbb8e170babd5990a` |
| #663 | `codex/opt_pcm_periods_20261213` | `8a972aeab51d0b3accb0e9a5f667809477271047` |
| #669 | `codex/mwh_tlb_ack` | `4150536d68d514662393fc851f350651b9fa1c13` |
| #683 | `codex/mwh_descriptions` | `78218c0f90329fc247da3a07c817bbec827ea252` |
| #684 | `codex/mwh_unix_ipc` | `c86aaf134839852d70f034e2fe1d731428dc4753` |
| #689 | `codex/clarke_local_ax_1213` | `ad22b84ffc39d77820745fb2b3e21295a3a58473` |
| #690 | `codex/clarke_image_resources_1213` | `1d3ec5e634e039651f515c3cfac9d9e36b3fc7aa` |
| #691 | `codex/clarke_webp_mux_1213` | `5b3b2cf8c33cffd327c2b5ac968f20c56facd0ec` |
| #692 | `codex/xos_opt_r3_20261213` | `b04ae1ad5af40c00bceffc8693f8d11e36ffe571` |
| #693 | `codex/mwh_shared_pages` | `601c18f2481ebae1e0caf3a05c65fcc1b176b0a6` |
| #694 | `codex/clarke_software_close_1222` | `a2b19ff0501b4db15df5f2228c0c73747c538992` |
| #695 | `codex/xos_notes_1222` | `2738a10b407596e7aa3b8e3d134020f71200a251` |
| #696 | `codex/vim_candidate_close_1222` | `b5a66996c226ce7fd2c5b344d0449f52b8cbeeb9` |
| #697 | `codex/mitnc_1_0_migration` | `bad0f0ad6156ac1d575fead5c7afee1c20d05c9c` |

## 整合修复与验证

本轮使用一棵工作树，主代理独占 Git、完整构建和客体；三个协作者先只读审查，
再按互不重叠范围补齐设备配置、端口元数据和最终源码核对。#697 合并提交为
`b2369147`。其余全部原始 head 均为整合分支祖先，按父先子后的提交图保留作者。
堆叠 PR 的目标统一改为 main，最终由 GitHub 对实际提交可达性确认合并状态。

修复内容如下。

- #614 保持默认拒绝 DMA，受控 GHCR 在线镜像显式选择可信 DMA；设备使用契约同步。
  #641 现有 DHCP 测试已有逐 resolver 授权；GHCR 客户端使用封存数字地址，保留其实际 TCP 规则。
- SQLite 的 VFS 摘要更新为实际 `1c3cc90c181309dd4c30cda704e83b1d49ca21da3dfa875a1c95421409cd3d08`，
  重建 XPK `e3476ddce54b76767dcc3b3bc6bf9c27c73d39987037ee3cbd3446e33a91543f` 并重新验包、客体验证。
- 全仓 ports 检查登记真实、唯一的本地 glibc profile；补齐 lwIP 0004/0005 来源头和 0005 清单，
  重新登记补丁字节摘要，补丁功能内容未改。
- 网络真实目标链接发现 `netif_find` 的 atoi 依赖。仅在该编译单元重命名为 freestanding
  `xos_lwip_atoi`，实现 ASCII 空白/符号/十进制和 int32 饱和，保留 IPv6。UBSan 边界与实际对象引用通过。
- Ubuntu 编译器拒绝桌面 response 的隐式空列表赋值，改为显式 `response{}`；普通及 ASan/UBSan 模型/客户端复验通过。
- 三个新增测试源补齐 MITNC 头；boot disk 的注入测试按解析后的临时路径比较，覆盖 macOS 的目录别名。
  主机测试失败时直接输出编译日志，CI 保存组合日志和回执。

冲突处理保留 #697 完整迁移工作记录，精确合并例外集；最终 281 项路径存在且无重叠。
桌面 main/session/package 脚本保留 #642 实现，WebP 构建保留 #691 实现并更新许可头。
MWH 与 #693 源码逐项核对，最终内核额外保留 #640 的用户返回判定、异常和调度检查。

### 实测

本地主机初始执行 48 套。所需输入补齐后的 Unicode、boot disk、SQLite、DNS、Vim
宿主检查通过；Linux 专用设备映射及 GNU 链接检查在组合 CI 通过。
Unicode 覆盖 2000719 个 UTF-8 擦除用例及全部码点宽度；DNS 生产代码 44 项 UBSan 通过。
新报告 23 个目录、352 个成员的 HEAD blob 摘要全部匹配；源许可检查 2578 项通过；
ports 全仓 54 项、零错误。新增本目录单独按平铺清单验证。

本地真实客体：终端 10 项（含八轮回收）；Mobius 两轮会话、应用故障及最终显式
response 版本复验；PCM 七项；包恢复十二类；DNS 出口与 epoch/UDP；Virtio 块写入、
重启读回、只读（8193 字节）；SQLite 六项（两次启动、提交查询、错误及资源回收）；
七补丁新 Vim 的终端编辑/保存/冷启动读回及单调超时边界均通过。

精确镜像、SDK、ELF、源与回执指纹在 [报告目录](../reports/open_pr_merge_20261224/README.md)。
本地运行使用 GCC 16.2.0、NASM 3.02、QEMU 11.1.2、Python 3.12.15；Linux MWH
CI 使用已验证的 SDK rootfs 及 QEMU 11.1.3，覆盖单核/四核原生执行域、动态应用、
异步信号、容量、描述符、socket/rights/seqpacket/pwait/memfd/pipe/混合 IPC 及单核 Linux 对照。
CI 最终状态与客体归档由 [PR #698 当前 head 的检查](https://github.com/Xiao-John/XylophoneOS/pull/698/checks)
保存；远端合并前核对全部检查成功和主线源树。

主要执行入口（各输出均为本轮独立目录）：

```sh
python3 -B scripts/license_audit.py --repository-only
python3 -B scripts/ports.py check --all
python3 -B scripts/build.py --output-dir "$SYSTEM" --trusted-dma-without-remapping
python3 -B tests/w1_wait_smoke.py --probe tty_exec --system "$SYSTEM" --output "$TTY_OUT"
python3 -B tests/mobius_session_guest.py --system "$SYSTEM" --rounds 2 --output "$MU1_OUT"
python3 -B tests/mobius_session_guest.py --system "$SYSTEM" --fault-child --output "$MU1_FAULT_OUT"
python3 -B tests/pcm_service_guest.py --system "$SYSTEM" --output "$PCM_OUT"
python3 -B tests/package_p2_journal_recovery.py --system "$SYSTEM" --output "$RECOVERY_OUT"
XOS_SDK="$GLIBC_SDK" python3 -B src/ports/_local/batch.py build --archives "$ARCHIVES" --packages "$SQLITE_PACKAGES" sqlite
python3 -B tests/lwip_dns_hardening.py --archive "$LWIP_ARCHIVE" --output "$DNS_HOST_OUT" --sanitize
XOS_LWIP_SOURCE_ARCHIVE="$LWIP_ARCHIVE" python3 -B scripts/build.py --output-dir "$NETWORK_SYSTEM" --trusted-dma-without-remapping --net-static-profile "$NETWORK_PROFILE"
python3 -B tests/net_egress_guest.py --system "$NETWORK_SYSTEM" --fixtures "$NETWORK_FIXTURES" --output "$NETWORK_OUT"
python3 -B scripts/build.py --output-dir "$BLOCK_SYSTEM" --virtio-block-instance 49 --trusted-dma-without-remapping
python3 -B tests/virtio_block_guest.py --system "$BLOCK_SYSTEM" --output "$BLOCK_OUT"
python3 -B src/ports/vim/build_probe.py --archive "$VIM_ARCHIVE" --sdk "$GLIBC_SDK" --profile src/ports/_local/profile.json --ncurses "$NCURSES" --output "$VIM_CANDIDATE" --jobs 4
python3 -B tests/vim_terminal_guest.py --system "$NETWORK_SYSTEM" --vim "$VIM_CANDIDATE/vim.elf" --terminfo "$TERMINFO" --output "$VIM_TERMINAL_OUT"
python3 -B tests/vim_timeout_guest.py --system "$NETWORK_SYSTEM" --candidate "$VIM_CANDIDATE" --sdk "$GLIBC_SDK" --profile src/ports/_local/profile.json --output "$VIM_TIMEOUT_OUT"
```

### 初次失败与范围

初次 host 调用缺少归档或输出选项的检查已用锁定输入重跑；macOS 不提供 Linux memfd/
固定非替换映射或 GNU linker 参数的三项检查由 Linux CI 实跑。Ubuntu 首次桌面编译失败
已修；随后三项 WebKit 交叉工具检查因 runner 不含项目工具链失败，这三项由本地
真实 x86_64-elf 工具链执行通过，Linux CI 保留原生适用项。网络初次目标链接失败已修并
通过真实 DNS 客体。终端首次客体在执行中发现工作区发生变化而拒绝出具通过结果，
重建并在干净提交上完整重跑通过。SQLite 初次 batch 因旧冻结 XPK 摘要拒绝，更新当前
元数据后重新验包和客体通过。手写 SQLite 驱动首次未使用 Guest 的关闭包装而失败，
修正后完整两次启动通过。上述初次失败与后续通过分别记录。

全仓 manifest 检查仍有 19 条格式问题，涉及 12 个既有报告目录；逐目录与本轮基线
相同，详见 limitations.json。完整 ClarkE/WebKit 重建、Qt/GPU 全矩阵、43 包全量重建、
物理设备/完整 VT-d NVMe 矩阵及仓库外网络配置继续按各专项资格；本轮提供组合范围的实测。
历史 SDK、ncurses 和运行库按其原绑定复用，SQLite 与 Vim 为当前源码新建产物。

最终交付后删除本轮精确 build 目录和 STATE_L 草稿，返回唯一、干净的 main 工作区。
后续功能工作按各专项路线继续，本轮仅完成开放 PR 收尾与组合合并。

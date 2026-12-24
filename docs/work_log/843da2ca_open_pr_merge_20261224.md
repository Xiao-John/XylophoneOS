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

执行中，结果将在合并前补齐。原 PR head 的已有 CI 仅属于各自候选。
临时日志位于 `build/pr_merge_20261224/`，持久结果按实际执行登记。

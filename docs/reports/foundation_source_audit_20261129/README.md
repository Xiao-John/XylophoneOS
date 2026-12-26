# F01–F09 frozen integration evidence and source audit

## Result and exact scope

The frozen integration at `259b4b962ba48e509e72332fe1e74bb4520ec1c8` (tree `7aeac27eea1f14ec0282ab287db79fcc2d4910b5`) preserves all selected module inputs and all existing evidence. Baseline is public main `de159d25f28235011c002fcd040b34cdc173ed52`.

All **19 current-round report directories and their 352 indexed leaf files** pass SHA-256, complete-directory coverage and path checks. All **384 report directories already present in the baseline have identical Git tree objects** in the frozen integration, including each filename, Git mode and file byte. The integration adds 14 report directories. F01, F04 and F05 evidence was already in the baseline.

The repository-wide evidence checker still reports **19 historical format errors in 12 directories**, exactly the same ordered failure list as the baseline. There are eight legacy manifest-schema errors and eleven object-valued hash entries where the current flat checker expects a SHA-256 string. All eleven entry names are safe relative paths. These are preserved historical format incompatibilities; this audit neither fixes their reports nor declares the whole report repository green. No new error was introduced.

The complete immutable-tree results are in [manifest_baseline.json](manifest_baseline.json), [manifest_final.json](manifest_final.json), [evidence_summary.json](evidence_summary.json) and [legacy_format_details.json](legacy_format_details.json). The latter two include the unchanged historical directory tree identities and exact legacy format details.

## Current-round evidence integrity

| Module | Frozen report directory | Indexed leaf files | Integrity |
|---|---|---:|---|
| F01 | `f01_firmware_map_20261129` | 13 | PASS |
| F01 | `f01_memory_integration_20261129` | 11 | PASS |
| F02 | `f02_bios_edd_20261129` | 26 | PASS |
| F02 | `f02_image_identity_20261129` | 2 | PASS |
| F02 | `f02_ordinary_20261129` | 6 | PASS |
| F03 | `f03_streamed_disk_20261129` | 48 | PASS |
| F04 | `f04_dynamic_guest_20261129` | 11 | PASS |
| F05 | `f05_capacity_guest_20261129` | 7 | PASS |
| F05 | `f05_capacity_host_20261129` | 4 | PASS |
| F06 | `f06_extended_threads_host_20261129` | 8 | PASS |
| F06 | `f06_native_first_attempt_20261129` | 6 | PASS |
| F06 | `f06_native_threads_20261129` | 9 | PASS |
| F06 | `f06_pthread_threads_20261129` | 15 | PASS |
| F06 | `f06_thread_reclaim_host_20261129` | 5 | PASS |
| F07 | `f07_integration_host_20261129` | 38 | PASS |
| F07 | `f07_vma_capacity_20261129` | 48 | PASS |
| F08 | `f08_descriptor_capacity_20261129` | 29 | PASS |
| F08 | `f08_profile_integration_host_20261129` | 32 | PASS |
| F09 | `f09_block_lifecycle_20261129` | 34 | PASS |

Integrity PASS describes the stored bytes and manifest coverage. It does not change any test outcome inside the report. In particular, `f06_native_first_attempt_20261129` remains a failed first attempt. Development, harness and fixture failures embedded in other reports retain their original outcomes and source bindings. Individual target qualifications remain bound to their recorded standalone sources; none is transferred to this combined tree by a matching file hash.

## Source retention

**81 selected production and verification files** have identical bytes and Git modes to their declared reviewed module or integration snapshots. [source_retention.json](source_retention.json) records the full source commit, source/final blob identities and SHA-256 for every comparison.

| Source group | Exact files |
|---|---:|
| F01 | 4 |
| F02 | 5 |
| F03 | 11 |
| F04 | 11 |
| F05 | 4 |
| F06 | 8 |
| F05/F06/F07 | 8 |
| F08/profile integration | 21 |
| F09 | 9 |

The whole `tasks.cpp` equals prepared F05/F06/F07 integration `657ba0d0`, retaining its process limits, extended thread arena/reclaim and VMA query together. The F03 publisher and reader equal `3372aad1`, including the F02 captured-input identity protections and only one initial payload digest assignment. F04 reader/producer inputs retain their original bytes. The F09 production driver, block backend and FatFs inputs equal `0b16ab7c`.

`scripts/build.py` is the explicit combined builder. Removing exactly its three added BIOS disk sections (assembler targets, artifact receipt entries and the `disk_boot_profile` field) makes it byte-identical to prepared mixed-profile builder `285bf97c`. Its complete difference is [composite_build.diff](composite_build.diff); FD and both VMA options retain the prepared implementation. This comparison does not claim the combined builder equals an older standalone builder without those additions.

Eight structural checks also pass: three native/GNU resource header pairs are identical, all three BIOS loader bodies still call/include the shared firmware normalizer, the publisher captures the payload digest once, and the combined builder has exactly the described additions.

## Links and ABI

The existing repository checkers pass against immutable Git inputs:

- **2,582 local links**, including Markdown anchors.
- **79 allocated syscall registry entries**, with source declarations matching the registry and reserved ranges.
- **73 historical source provenance entries**, rechecked against their declared original Git commit.
- **27 current ABI quick-reference entries** match their current headers, with duplicate syscall-number checks retained.

[documentation_binding.json](documentation_binding.json) records the checker hashes and method. [frozen_docs_report.json](frozen_docs_report.json) and [frozen_abi/abi_doc_report.json](frozen_abi/abi_doc_report.json) contain the results. The initial clean-checkout runs in `docs/` and `abi/` returned the same reports. When a parallel worker later created new combined evidence/work-log files, immutable-tree reruns excluded them and reproduced the exact counts.

## Reproduction and limits

Run from the repository root containing the recorded Git objects:

```sh
python3 build/audit_final/audit_frozen_evidence.py
python3 build/audit_final/audit_source_retention.py
python3 build/audit_final/audit_frozen_docs.py
```

The local audit scripts use the unmodified repository checking functions with a narrow Git-backed path adapter. Regular evidence files are read with `git cat-file --batch`; the legacy indexed archive is read directly from its committed blob. Inputs are selected by the recorded commits, so concurrent untracked report publication cannot change the evidence set. The checker itself has identical bytes in baseline and final. No evidence directory in the frozen revision contains a symlink.

This audit creates files only under `build/audit_final`. It does not edit production code, documentation or historical reports and does not build a system or start QEMU. It covers the already frozen directories, source retention, local links and basic ABI consistency. New combined target/QEMU evidence being produced in parallel is outside this revision and requires its own later manifest/source audit. External HTTP links, hardware/ECS, UEFI, NVMe/IOMMU and new runtime qualification are not asserted by this read-only audit.

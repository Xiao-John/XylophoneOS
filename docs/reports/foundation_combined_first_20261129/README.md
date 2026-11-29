# F01–F09 combined qualification

**Qualification incomplete: the modern Virtio streamed-install suite exceeded
its original 900-second installation budget. All other completed suites below
passed.** The combined production source is frozen at
`259b4b962ba48e509e72332fe1e74bb4520ec1c8`, tree
`7aeac27eea1f14ec0282ab287db79fcc2d4910b5`. New report files are outside that
source revision. This qualification uses newly built systems and a newly built
GNU SDK from the combined source. It does not transfer an earlier module's
runtime result to a later source revision.

The equivalent production source is publicly available at
[609aef3112b8250e5a8baa1b5fe2927b7c696234](https://github.com/Xiao-John/XylophoneOS/commit/609aef3112b8250e5a8baa1b5fe2927b7c696234).
Its mapping to the actual execution source is recorded below.

## Source and build identities

Public main `de159d25` already contained F01, F04 and F05. The integration adds
the reviewed F06/F07/F08 preparation, F02 image/source-identity protections,
F03 single-disk streaming and F09 block lifecycle changes. The work log
[863376d1](../../work_log/863376d1_foundation_combined_integration.md) records
the exact selected commits and conflict decisions.

| System | Build ID | Actual policy | Purpose |
|---|---|---|---|
| Ordinary ATA | `946b7bec8a279878` | FD 512, anonymous VMA 512, other VMA 1024; probe disabled | FD, VMA, GNU pthread, dynamic ELF, memory/display and ATA block acceptance |
| Default VM probe | `e659f8d729c504e5` | FD 256, anonymous VMA 256, other VMA 512; probe enabled | VM2 and VM3 failure/lifecycle regression |
| Ordinary modern Virtio | `755696607e880f6b` | FD 512, anonymous VMA 512, other VMA 1024; probe disabled; sealed PCI instance 49 | Single-disk streamed source and modern/transitional block acceptance |

All systems retain 64 process slots, the explicit 128-thread mode and the
legacy thread modes. The ordinary systems use the same expanded resource
profile as the new GNU static SDK. For this expanded ordinary profile, the
installed kernel, native SDK, GNU sysroot and GNU terminal-support headers
match byte-for-byte:
SHA-256 `6d59505fb6b3f47cd933c2031630eae74c652078aa42bf7dd4d1f725a986abfc`.
The exact header is [expanded_resource_profile.h](expanded_resource_profile.h).
Policy metadata matches across these build layers as well.

The GNU SDK completed with `status=static_sdk_built`, using the verified
glibc 2.44 archive with SHA-256
`37f600f2bef3c5e8300147059568b2a2e40a7ad6ccc65ce942556d49429cc667`.
Its original manifest SHA-256 is
`d8694147008e3fac9c6682ae17a223682254a7e2281cb79820aeb11688869587`.
[final_build_bindings.json](final_build_bindings.json) records the three ISO
and manifest identities and all resource policies. Complete system, native
SDK, GNU SDK and terminal-support receipts are retained as deterministic
`.json.gz` files in this directory. Build-time `guest_qualification: not_run`
fields remain unchanged: the following reports record the subsequent runs.

After all these target runners had exited, including the streamed timeout,
[final_binding_verification.json](final_binding_verification.json) rechecked
each system's 2,524 source entries and 328 artifacts, each complete native SDK
file/directory inventory, the GNU SDK's 411 inputs and 1,150 artifacts, and
terminal support's 172 inputs and 173 artifacts. Every identity check passed;
the receipt separately retains `streamed_outcome=failed`. Identity equality
does not convert that failed acceptance into a successful run.

## Actual combined results

Counts describe the named runner's cases or executions; they are not one
interchangeable assertion count.

| Acceptance | Result | Evidence and observed behavior |
|---|---|---|
| VMA capacity | 5 checks passed | [Report](vma_report.json): actual 512/1024 policy, strict query validation, cross-page read-only output atomicity, aliases/bounds, hidden/decommit/recommit/W+X, fragment exhaustion rollback, split/merge and reclaim. |
| FD capacity, native and GNU | 4 executions passed | [Report](fd_report.json): each family runs twice, opens 508 distinct files through FD 511, returns matching capacity 512, protects `O_TRUNC` on allocation failure and checks alias/CLOEXEC/reuse. Six offline samples also match. |
| GNU pthread 128 and legacy | 4 executions passed | [Report](threads_report.json): two extended executions each perform three 128-thread rounds; legacy create/join and detached/TSD suites also pass. Overflow is atomic, TLS/TSD/names/guard attributes/stale-TID behavior is checked, and resources recover exactly. |
| Dynamic ELF reader host | 78 cases passed | [Report](dynamic_host_report.json): 39 ordinary and 39 ASan/UBSan cases use current producer, closure, reader and shared headers. Fresh large fixtures pass; truncated and trailing-byte producer inputs are rejected. |
| Dynamic ELF reader guest | 3 checks passed | [Report](dynamic_guest_report.json): four large pinned objects, three exact mappings, BSS, RX, release/reuse and actual read-only/NX faults with reclaim. |
| Modern Virtio streamed source | Failed: installation timeout | [Report](streamed_report.json): the 128-byte boot-reference check and initial complete 40 MiB source hash passed, but the install-complete marker did not arrive within the original 900-second budget. Later cold-boot and negative checks were not reached. |
| Memory and display | 1 GiB and 5 GiB profiles passed | [Report package](../foundation_memory_combined_20261129/README.md): same ordinary expanded ISO, real physical allocation at 4 GiB in the 5 GiB case, 23 display checks per profile, exact framebuffer bytes and resource restoration. |
| VM2 and VM3 | 27 checks passed | [Report package](../foundation_vm_combined_20261129/README.md): pages 9, pin/continuation foundation 10, lifecycle 3, native/newlib libc 5; default probe policy and exact recovery. |
| Block backends | 13 checks, 8 QEMU boots passed | [Report package](../foundation_block_combined_20261129/README.md): ATA 3, modern Virtio 5, transitional-modern Virtio 5, MBR partition discovery, 8,193-byte write/sync/cold/offline readback, ordinary-process authority rejection and both Virtio read-only whole-disk digests unchanged. |

Every FD execution and GNU pthread execution returns to the same recorded
resource vector `(free_pages=129338, tasks=3, completions=1)`. The VM probe's
separate baseline is `(129455, 4, 1)`; its foundation runner intentionally
removes a demo process before the final idle check, producing the independently
verified baseline `(129477, 3, 1)`. These differences come from explicit system
profiles and test setup, not an averaged or relaxed recovery condition.

The dynamic guest uses the bounded interpreter/bootstrap fixture and the real
production mapping path. It does not qualify the GNU dynamic linker. The GNU
pthread fixture explicitly requires the current `pthread_cancel` result
`ENOTSUP`; it does not claim pthread cancellation support. The
standalone F06 native forced-cancellation and guard-fault evidence retains its
own earlier source identity.

The frozen source was also checked with the 9-case boot-disk host suite,
production pinned-source reader under UBSan and the real-PTE copyout/thread
reclamation host fixture. Their output files begin with `final_boot_` and
`final_kernel_`. [final_source_review.json](final_source_review.json) records
the initial 26 selected-file comparisons. The independent
[source audit](../foundation_source_audit_20261129/README.md) expands this to
81 selected source files, ABI and documentation checks. It preserves all 384
pre-existing report trees and records the same 19 historical manifest-format
errors as the baseline. It does not declare the entire historical report
repository format-clean.

## First attempts and execution environment

The first FD and streamed-source attempts failed before the first kernel
prompt because the execution environment refused QEMU's Unix QMP socket.
Their reports, empty serial files, QEMU diagnostics and driver traces remain
published under `fd_transport_failure_` and `streamed_transport_failure_`.
They retain `status=failed`. The retries use separate, fresh output directories
and the supported `XOS_QMP_TRANSPORT=pipe` transport; no production source,
runner, expected assertion or timeout was changed for those retries.

The pipe-transport streamed retry reached the real Files service, verified the
entire 41,943,373-byte source and continued writing its installation disk. It
then exceeded the unchanged 900-second wait for
`[files] dash installed bytes=41943373`. The runner closed QEMU and wrote a
failed report. Its disk, source, boot-reference bytes, original image receipt,
serial output and diagnostics remain retained separately. This is a real
acceptance failure, distinct from the earlier pre-boot transport rejection;
no cold-boot, mismatched-source or sparse-u64 success is claimed from this run.
The throughput cause is under investigation. This report will not relabel the
failed result or lower its expected payload size.
[streamed_failure_bindings.json](streamed_failure_bindings.json) records all
eight original failure-artifact hashes, including the complete post-timeout
disk; the original image receipt describes its separate pre-boot state.

The actual pinned tools are GCC/G++ 16.2.0, NASM 3.02 and QEMU 11.1.3. Guest
runs use QEMU TCG, one CPU and disabled networking. Ordinary capacity, thread,
ELF, VM and block runs use 512 MiB; memory acceptance separately uses 1 GiB
and 5 GiB. GNU compilation used two jobs. Complete build and driver logs are
included with explicit names.

## Reproduction

Use the public source commit above and pinned XOS toolchain. Its complete
build-manifest source inventory matches the executed local source. Build the
three systems and GNU SDK into new output directories:

```sh
python3 scripts/build.py --output-dir build/final_system_extended --descriptor-capacity 512 --vma-anonymous-capacity 512 --vma-other-capacity 1024
python3 scripts/build.py --output-dir build/final_system_vmprobe --vm1-probe
python3 scripts/build.py --output-dir build/final_system_virtio49 --virtio-block-instance 49 --descriptor-capacity 512 --vma-anonymous-capacity 512 --vma-other-capacity 1024
python3 scripts/build_glibc_sdk.py --archive "${XOS_GLIBC_ARCHIVE}" --output build/final_glibc_extended --jobs 2 --descriptor-capacity 512 --vma-anonymous-capacity 512 --vma-other-capacity 1024
export XOS_QMP_TRANSPORT=pipe
python3 tests/foundation_vma_capacity_guest.py --system build/final_system_extended --output build/final_vma_capacity_guest
python3 tests/foundation_fd_capacity_guest.py --system build/final_system_extended --glibc-sdk build/final_glibc_extended --output build/final_fd_capacity_guest_qualified
python3 tests/extended_threads_guest.py --system-build build/final_system_extended --glibc-build build/final_glibc_extended --output build/final_extended_threads_guest
python3 tests/dynamic_closure_host.py --output build/final_dynamic_closure_host
python3 tests/foundation_dynamic_reader_guest.py --system build/final_system_extended --fixture-build build/final_dynamic_closure_host --output build/final_dynamic_reader_guest
python3 tests/streamed_boot_guest.py --system build/final_system_virtio49 --backend virtio --output build/final_streamed_virtio_guest_qualified
```

The sibling memory, VM and block reports provide their exact entry points.
Paths above identify fresh run directories; an existing successful or failed
evidence directory must not be reused. The complete GNU SDK is built from
source for this policy rather than retagged from another resource profile.

## Publication and integrity

This directory has one flat `manifest.json` integrity root. Every published
leaf file is indexed there. [original_hashes.json](original_hashes.json)
records each original file's SHA-256, public filename/hash and transformation.
[original_run_bindings.json](original_run_bindings.json) preserves original
runner-manifest hashes and complete original file inventories, including the
external executable/object artifacts, and records verification of every listed
original file. Complete generated ISO, disk, ELF and object files stay as
identified rebuildable artifacts rather than claimed public package leaves.

All serial logs retain their original bytes, line endings and prompt spaces.
Some command-bearing logs/reports contain host locations; only checkout,
archive-source, tool, interpreter and temporary paths become named `${XOS_*}`
parameters. System/SDK receipts are compressed losslessly after that same path
transformation, with a deterministic gzip timestamp. Status, check results,
resource numbers and digest values are not rewritten. The ledger distinguishes
these portable derivatives from byte-preserved files. The public scanner
inspects compressed content as well as plain files.

The module-specific publication has a different commit identity.
[public_source_mapping.json](public_source_mapping.json) verifies all 2,524
source entries from each of the three system manifests against publication
preparation `aacc27900c47a6db955f5f210d16564735a64d36`, and records identical
production, builder, test and license Git subtree IDs. It also records the nine
separate PR numbers. The public commit `609aef3112b8250e5a8baa1b5fe2927b7c696234`
has exactly the preparation tree `5d94a698f75864c191efd333866e955be752f1f3`.
The package retains the actual local source and tree used to build and run,
while the mapping describes the equivalent source bytes at publication. New
documentation does not rebind an existing module's frozen report or silently
amend a build-time receipt.

## Boundaries

These runs do not qualify physical hardware, real cloud instances, UEFI, SMP,
NVMe, IOMMU/untrusted-DMA isolation, power-loss atomicity, hotplug, online resize
or long-term stress. They do not run the full 4,096-position VM2 allocation
sweep, a fresh C++ threading SDK, Qt VM3, the dedicated COW2 parent-exit-before-
child-write case, or GNU shared online loading with 128 threads. The combined
tree does not repeat the standalone F05 64-process exhaustion guest. The VM3
libc run uses native/newlib, while the explicit FD and pthread runs above use
the new GNU static SDK. Separate module evidence retains its stated coverage;
this package makes no broader complete V1–V7 VM or GNU dynamic-loader claim.

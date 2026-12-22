# F01–F09 repaired integration qualification

**H2 qualification is incomplete: the streamed guest failed after a native
client reply-wait error. All other repeated combined gates below passed.**
The window-repaired production source is frozen at
`2a620d80ec5d5b8241d4a6dc87b38f76a2f34234`, tree
`dd988ab212d021bceb54fcb5bfde5003e8cb87fb`. Each target system below was rebuilt
from that source. The failed guest remains failed despite the complete file
later observed by a separate read-only disk diagnostic.

The equivalent production source is available at public commit
[b5fc5ece455caf35ca93b97488ac4eb1fda5d114](https://github.com/Xiao-John/XylophoneOS/commit/b5fc5ece455caf35ca93b97488ac4eb1fda5d114),
tree `85fc24e65c3140c4325ff4d6d2fcc1fe545b6200`.
[public_source_mapping.json](public_source_mapping.json) verifies all 2,524
source entries in each new system against that tree and preserves the distinct
execution/publication commit identities.
[h2_source_audit.json](h2_source_audit.json) independently checks that identity,
the narrow source delta and available retention evidence. It explicitly
distinguishes the observed 182-file rename comparison from a persistent
pre-move hash receipt, which was not created. It makes no runtime-pass claim.

## Original failure and the bounded repair

The first combined candidate used local source `259b4b96` and equivalent
public source `609aef3112b8250e5a8baa1b5fe2927b7c696234`. Its modern Virtio
streamed install verified the complete 41,943,373-byte source but did not emit
the installation-complete marker within the original 900-second budget. Other
combined suites passed. The complete first candidate remains unchanged in
[foundation_combined_first_20261129](../foundation_combined_first_20261129/README.md),
including its failed result, original disk and log bindings, and all 181
indexed leaf files. That directory was moved without changing any file byte.
Its earlier memory, VM, block and source-audit sibling reports also retain
their original identities.

The original installation window was 3,800 bytes, while a pinned Files read
response can contain 3,798 bytes. Each full installation window therefore
required a second two-byte read. Both sizes also produced partial-sector
accesses. The repair computes one window as the smaller request/response
capacity rounded down to a whole 512-byte sector: **3,584 bytes**. Admission
hashing and staged installation now use that same window; an arbitrary final
tail retains its real length.

Only two production declarations change, plus the actual source-reader host
fixture. The fixture checks 40 MiB plus 333 bytes, 11,703 single-read windows
per pass, the 3,405-byte tail, every copied byte, complete digests, larger
unaligned caller requests and the existing short-read/failure cases.
[h2_source_delta.json](h2_source_delta.json) and
[h2_source_delta.diff](h2_source_delta.diff) record the exact three-file delta.
All twelve guest/dynamic-host entry points remain byte-identical. The payload
size, 900-second assertion, ABI, permissions, pin lifetime, SHA admission,
staged publication and F09 waiting strategy are unchanged.

## Actual builds and SDK identity

| System | Build ID | Policy and use |
|---|---|---|
| Ordinary ATA | `b218acc64b144a0d` | FD 512, anonymous VMA 512, other VMA 1024; probe disabled; capacity, pthread, dynamic ELF, memory and ATA block gates |
| Default VM probe | `5410f427fa26a61d` | FD 256, anonymous VMA 256, other VMA 512; probe enabled; VM2/VM3 gates |
| Ordinary modern Virtio | `1d2903453b891a0a` | FD 512, anonymous VMA 512, other VMA 1024; probe disabled; sealed PCI instance 49; streamed source and Virtio block gates |

Before acceptance, each new system passed verification of all 2,524 source
entries, 328 system/SDK artifacts and the complete 258-file native SDK tree.
The two expanded profiles have matching metadata and six byte-identical
kernel/native/GNU/terminal profile headers. Their SHA-256 is
`6d59505fb6b3f47cd933c2031630eae74c652078aa42bf7dd4d1f725a986abfc`.
[final_build_bindings_v2.json](final_build_bindings_v2.json) records the exact
system and ISO identities. Complete system/native-SDK receipts and build
logs are published alongside the generated profile header.

The GNU SDK is the original completed static SDK, not a new or relabeled build.
The repair changes none of its **411 source inputs and 1,150 artifacts**, nor
terminal support's **172 inputs and 173 artifacts**. Every input and artifact
was rehashed at H2, and the three-file delta has an empty intersection with
both input sets. [final_glibc_reuse_v2.json](final_glibc_reuse_v2.json) records
that proof. The original SDK manifest remains
`d8694147008e3fac9c6682ae17a223682254a7e2281cb79820aeb11688869587`, retaining
its original source identity and `status=static_sdk_built`. Its new H2 guest
qualification is recorded separately below. Build-time
`guest_qualification: not_run` values remain unchanged in all receipts.

## H2 execution results

Counts describe each runner's own checks or executions; they are not summed
as one interchangeable assertion count.

| Gate | H2 result | Scope |
|---|---|---|
| Modern Virtio streamed source | Failed | [Report](streamed_report.json): initial complete-source hash passed, then serial reported `bundle-write error=-8` and `bootstrap error=-8`; the original 900-second installation-marker assertion expired. Later phases were not reached. |
| VMA capacity | 5 passed | Actual 512/1024 query and strict request rejection, read-only output atomicity, aliases/bounds, hidden/decommit/recommit/W+X, fragmentation rollback, split/merge and reclaim. One preserved preflight failure precedes the passing unchanged rerun. |
| FD native/GNU | 4 executions passed | [Report](fd_report.json): each family twice; 508 distinct files through FD 511, capacity queries, exhaustion/O_TRUNC protection, alias/CLOEXEC, reuse and offline samples. |
| GNU pthread | 4 executions passed | [Report](threads_report.json): two extended executions of three 128-thread rounds, plus legacy join and detached/TSD checks. |
| Dynamic ELF host | 78 passed | Fresh H2 fixtures; 39 ordinary and 39 ASan/UBSan cases, large closure and producer length negatives. |
| Dynamic ELF guest | 3 passed | [Report](dynamic_guest_report.json): large pinned closure, exact mappings/BSS/RX, release/reuse and actual read-only/NX faults. |
| Memory/display | Both profiles passed | [Memory report](memory_README.md): the same rebuilt expanded ATA ISO at 1 GiB and 5 GiB, a real physical page at 4 GiB in the larger guest, 23 display checks per profile, exact framebuffer bytes and precise recovery. |
| VM2/VM3 | 27 passed | [VM report](vm_README.md): pages 9, foundation pins/continuations 10, lifecycle 3 and native/newlib libc 5, with the same default probe scope as the first candidate. |
| Block backends | 13 checks, 8 boots passed | [Block report](block_README.md): ATA 3, modern Virtio 5 and transitional-modern Virtio 5, including cold readback and read-only disk hashes. |

GNU thread checks cover guard attributes and stack placement. Hardware guard
fault and native forced cancellation have their own earlier F06 evidence;
they are not silently attributed to this GNU run. `pthread_cancel` explicitly
returns the current `ENOTSUP`, without claiming pthread cancellation support.
The dynamic reader guest uses the bounded interpreter/bootstrap fixture and
does not qualify the GNU dynamic linker. VM3 libc uses native/newlib; the
explicit FD and pthread gates use the verified GNU static SDK.

All four FD executions and all four GNU thread executions return exactly to
the H2 baseline `(free_pages=129339, tasks=3, completions=1)`. The VMA and
dynamic-reader guests independently report the same baseline and exact
restoration. These are the newly observed H2 values, not copied from the first
candidate's distinct baseline. Memory/display separately restores its
1 GiB and 5 GiB baselines recorded in the memory report.
The default VM probe independently restores `(129456, 4, 1)`; its final
foundation idle case intentionally removes a demo process and restores
`(129478, 3, 1)`. These H2 observations also remain distinct from the prior
candidate's values.

The first H2 VMA attempt stopped before executing its probe: the existing
command helper accepted an earlier shell prompt and returned a partially
received resource line ending at `completions=`. Its strict parser rejected
that incomplete line. The report contains zero completed checks and remains
`failed` under the `vma_startup_failure_` prefix. A single fresh-directory run
using the identical system, SDK, source, runner and assertions passed all five
checks. Both execution receipts and complete logs are preserved. The runner
and timeout remain unchanged.

## H2 failure diagnosis

The source-read window change alone did not complete qualification. The real
H2 supervisor binary resolves its weak session-exchange hook to address zero,
so FileUI uses the native `file::client` fallback. FileUI never sets a finite
deadline. That fallback nevertheless performs at most 8,192 receive/yield
iterations and synthesizes `file::status::would_block` (`-8`) when they run out.
This count is unrelated to elapsed time or completion of a pending operation.
The Files service's replace-chunk and replace-commit branches do not produce
that status; ordinary storage failures map to `io` (`-7`).

[h2_file_client_failure_diagnosis.json](h2_file_client_failure_diagnosis.json),
[the linked call disassembly](h2_file_client_call.txt) and
[symbols](h2_file_client_symbols.txt) record the concrete source/binary evidence.
The shared `bundle-write` label alone does not identify which RPC exhausted its
poll count. The following `bootstrap` error concerns a separate `hello.elf`
replacement and does not prove the dash destination was absent.

A separately reproduced **read-only** FAT analysis found `/USR/BIN/DASH`
already published with all **41,943,373 bytes**, the source's complete SHA-256
`6e21e11d5e3f6dc31e34cd8f14dbf1a50e45d068af4b31cc8cac54205ef7b80b`,
10,241 clusters, matching FAT copies and no staging, journal or backup entries.
The reproduced diagnostic measured the complete disk digest before and after;
both are `81b3feee3a773c0edb2b3474b4f9afcd3fd21c949d944fa9766dff0ffd3309b9`.
[Its script](h2_fat32_readonly.py) opens the image with `rb` and only prints
JSON; [its report](h2_fat32_readonly_report.json) also explicitly marks the
initial exploratory observation as lacking a pre-read digest. No earlier
digest or timestamp was invented.

This is strong evidence of a completion-reply misclassification, not evidence
that the guest acceptance succeeded. The runner's report, serial and QEMU logs
remain unchanged. No cold-boot execution, source-hash rejection or sparse-u64
result is claimed from H2. [Failure artifact bindings](final_streamed_failure_bindings_v2.json)
cover the original post-exit image and seven other original files. A later
transport fix requires a new source identity and new target qualification.

After every H2 target runner had exited, including this failure,
[final_binding_verification.json](final_binding_verification.json) rechecked
all three complete source/system/native-SDK receipts and GNU/terminal inputs
and artifacts. The identity checks passed while retaining
`streamed_outcome=failed`. The later
[GNU intermediate cleanup receipt](gnu_intermediate_cleanup.json) preserves
the manifest and all delivered artifact hashes before and after removing only
the regenerable extracted source/configure intermediates.

## Reproduction

Use the pinned XOS toolchain and the exact H2-equivalent public source recorded
in the final source mapping. All output directories must be fresh:

```sh
python3 scripts/build.py --output-dir build/final_system_extended_v2 --descriptor-capacity 512 --vma-anonymous-capacity 512 --vma-other-capacity 1024
python3 scripts/build.py --output-dir build/final_system_vmprobe_v2 --vm1-probe
python3 scripts/build.py --output-dir build/final_system_virtio49_v2 --virtio-block-instance 49 --descriptor-capacity 512 --vma-anonymous-capacity 512 --vma-other-capacity 1024
export XOS_QMP_TRANSPORT=pipe
python3 tests/streamed_boot_guest.py --system build/final_system_virtio49_v2 --backend virtio --output build/final_streamed_virtio_guest_v2
python3 tests/foundation_vma_capacity_guest.py --system build/final_system_extended_v2 --output build/final_vma_capacity_guest_v2_retry
python3 tests/foundation_fd_capacity_guest.py --system build/final_system_extended_v2 --glibc-sdk build/final_glibc_extended --output build/final_fd_capacity_guest_v2
python3 tests/extended_threads_guest.py --system-build build/final_system_extended_v2 --glibc-build build/final_glibc_extended --output build/final_extended_threads_guest_v2
python3 tests/dynamic_closure_host.py --output build/final_dynamic_closure_host_v2
python3 tests/foundation_dynamic_reader_guest.py --system build/final_system_extended_v2 --fixture-build build/final_dynamic_closure_host_v2 --output build/final_dynamic_reader_guest_v2
```

A fresh GNU SDK may instead be built from the recorded glibc 2.44 archive using
`scripts/build_glibc_sdk.py`, `--jobs 2`, FD 512 and VMA 512/1024. Reusing an SDK
requires the full recorded input/artifact equality; matching a version label
alone is insufficient. The memory, VM and block leaf READMEs give their exact
entry points and the original fixed scope.

## Evidence structure

This H2 directory uses one flat `manifest.json`. The main `original_hashes.json`
ledger covers the capacity/thread/ELF/streamed runs and complete build receipts;
`original_run_bindings.json` retains their original inventories and executable
bindings. Memory, VM and block have their own prefixed original-binding records,
all under this same root manifest. No generated executable, ISO or large disk
is claimed as a public package leaf.

Serial logs retain original bytes and line endings. Command-bearing reports
and logs use explicitly documented host-path substitutions only; result values,
checks and digest fields retain their original values. Full receipts use
deterministic gzip after that path transformation. The public scanner inspects
compressed contents as well as plain files. The failed first candidate and all
earlier module reports remain separately frozen, without changed outcomes or
source bindings.

## Boundaries

The scope remains the earlier combined scope. Physical hardware, real cloud
instances, UEFI, SMP, long-term stress, NVMe, IOMMU/untrusted DMA, power-loss
atomicity, hotplug and online resize are not qualified. The full 4,096-position
VM2 sweep, fresh C++ threading SDK, Qt VM3, dedicated COW2 parent-exit-before-
child-write case, GNU shared online loading with 128 threads and a combined
repeat of the standalone 64-process exhaustion guest remain unrun. This
package does not claim complete V1–V7 VM or GNU dynamic-loader qualification.

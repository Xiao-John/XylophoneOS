# F01–F09 combined foundation qualification — H3

**The defined H3 combined qualification passed.** The complete modern Virtio
streamed-source retry finished all six checks with an observed runner exit
code of 0. The VMA, descriptor, GNU pthread, dynamic ELF, memory/display, VM
and block gates below also passed on the new H3 systems and fresh GNU SDK.
This result covers the stated configurations and checks; the unqualified
hardware and additional scopes remain listed at the end of this report.

The actual execution source is local commit
`49ba054a014c30dd3ad7bb54613c1275c5e83125`, tree
`dca63bace8adacda422d48ff2c96f5724c950941`. Three new systems and a fresh GNU
static SDK were built from this source. The equivalent public source is
[79d0be61d13ce3bcd88eb3c598ef4dd7eac61f6e](https://github.com/Xiao-John/XylophoneOS/commit/79d0be61d13ce3bcd88eb3c598ef4dd7eac61f6e),
tree `845d3b72dad8f675f403e5b2556df8485a5808c9`.
[public_source_mapping.json](public_source_mapping.json) checks all 2,524
entries for each system against that public tree. Execution receipts retain
the local source identity actually used for the builds.
[h3_source_audit.json](h3_source_audit.json) independently verifies source and
artifact identities, fresh SDK inputs and preserved candidate bytes/modes; it
does not declare any target or combined pass.

## Two preserved failures and the H3 repair

| Candidate | Actual source | Outcome preserved in its original report |
|---|---|---|
| H1 | Local `259b4b96`, public `609aef3112b8250e5a8baa1b5fe2927b7c696234` | Full source hash passed, but the modern Virtio installation marker did not appear within the original 900-second expectation. Later streamed phases were not reached. |
| H2 | Local `2a620d80`, public `b5fc5ece455caf35ca93b97488ac4eb1fda5d114` | After the bounded read-window repair, the guest reported `bundle-write error=-8` and `bootstrap error=-8`; the original install expectation expired. A later read-only disk diagnostic found the complete published file, but the guest remained failed. |
| H3 | Local `49ba054a`, public `79d0be61` | The defined combined scope passed on three fresh systems and a fresh GNU SDK. The first streamed execution remains recorded as interrupted; the complete retry passed all six checks. |

The complete failed candidates remain in
[the first package](../foundation_combined_first_20261129/README.md) and
[the second package](../foundation_combined_second_20261129/README.md), with
their original results and source/artifact bindings. The earlier memory, VM,
block and source-audit sibling reports also remain unchanged. H1's observed
182-file rename comparison was not saved as a persistent pre-move receipt;
that limitation remains explicit in the H2 audit.

H2 was frozen with 253 leaves plus its manifest. Before its rename, all 254
files were inventoried with SHA-256, size, actual permission mode and Git file
mode, written durably and read back. The destination was then checked against
that saved inventory with exact equality. The original
[pre-move inventory](h2_report_pre_move_inventory.json) and
[rename receipt](h2_report_rename_receipt.json) are retained here unchanged.
These records describe the external H2 package; they do not alter its manifest
or create a new result for the failed guest.

H2 had already aligned the common Files read/write window to 3,584 bytes,
removing a 3,798+2 byte split caused by the original 3,800-byte install buffer.
That change retains the real final tail and the existing pin, hash, bounds and
transaction-publication rules. Its source-reader fixture covers the actual
40 MiB plus 333 byte input, 11,703 single-read windows per pass and the
3,405-byte tail.

H3 addresses the separate completion-wait defect exposed by that run. The
actual H2 supervisor used the native `file::client` fallback with deadline
zero. It nevertheless stopped after 8,192 receive/yield iterations and
synthesized Files `would_block` (`-8`). The shared serial error label did not
identify the exact RPC, but the read-only FAT diagnostic found all 41,943,373
bytes already published with the expected full hash, matching FAT copies and
no transaction remnants. These facts support a client completion-reply
misclassification; they do not make the old guest pass.

The H3 production change is confined to `src/user/sdk/file_client.cpp`.
Zero-deadline calls retain the outstanding request and wait through the
existing authenticated `file_reply_until` mode 4 with the infinite deadline
sentinel. Only the old-kernel invalid-operation result selects the unbounded
yield fallback. Other uncertain wait failures or malformed responses poison
the session instead of replaying a potentially committed operation. The
finite-deadline branch and legitimate service `would_block` replies remain
supported. No kernel ABI or F09 driver change is part of this repair.

[h3_source_delta.json](h3_source_delta.json) and
[the exact diff](h3_source_delta.diff) bind the production file and four host
test files to source-only repair `72b27329`. All twelve existing guest and
dynamic-host entry points remain byte-identical. The 40 MiB + 333 byte payload,
900-second install expectation, permissions and target assertions were not
relaxed. The separate repair host evidence covers ordinary and sanitizer
native 35, GNU 63+16, kernel 18 and FB0 client checks; target qualification is
recorded separately below.

## New builds and matching SDKs

| System | Build ID | Profile and use |
|---|---|---|
| Ordinary ATA | `8619656f7f2d1091` | FD 512, anonymous VMA 512, other VMA 1024; probe disabled; capacity, pthread, dynamic ELF, memory/display and ATA block gates |
| Default VM probe | `bea924f488e8396d` | FD 256, anonymous VMA 256, other VMA 512; probe enabled; VM2/VM3 gates |
| Ordinary modern Virtio | `49749d3cc927b568` | FD 512, anonymous VMA 512, other VMA 1024; probe disabled; sealed PCI instance 49; streamed source and Virtio block gates |

Before acceptance, every system passed verification of all 2,524 source
entries, 328 system/SDK artifacts and the complete 258-file native SDK tree.
[final_build_bindings_v3.json](final_build_bindings_v3.json) records the exact
system, ISO and native-SDK identities. Full system/native-SDK manifests and
build logs are included alongside the generated expanded profile header.

Both old SDK input sets contain the changed native client: GNU has 411 source
inputs and terminal support has 172. H3 therefore uses a completely new
`build/final_glibc_extended_v3`, built with jobs=2 from the authenticated glibc
2.44 archive whose SHA-256 is
`37f600f2bef3c5e8300147059568b2a2e40a7ad6ccc65ce942556d49429cc667`.
The fresh SDK manifest is
`381b2e581b88781bfb3ef296d4d20b0a342eaf2e67f1d62b53b92d2ee2a2138b`,
with status `static_sdk_built`. The old SDK remains a separate H1/H2 artifact.

[h3_fresh_sdk_bindings.json](h3_fresh_sdk_bindings.json) verifies all 411 inputs
and 1,150 GNU artifacts, plus all 172 inputs and 173 terminal artifacts. Its
comparison with the prior SDK identifies the changed client input and records
that the old SDK was not reused. All six expanded kernel/native/GNU/terminal
profile headers have SHA-256
`6d59505fb6b3f47cd933c2031630eae74c652078aa42bf7dd4d1f725a986abfc`.
The default VM probe retains its own default capacity profile.

The source-signature verification report is included unchanged. The public
gpgv status and human-readable log are identity-redacted derivatives, as
documented below; their original SDK/build bytes remain retained.
All 53 SDK build-step logs were verified against the original SDK manifest;
large logs are published as deterministic gzip. Original build-time
`guest_qualification: not_run` values are preserved in the immutable build
receipts; the actual later guest results are recorded here instead.

## H3 execution results

Counts describe each runner's own checks or executions. They are not added
into one interchangeable assertion count.

| Gate | Current H3 result | Actual scope |
|---|---|---|
| Modern Virtio streamed source | 6 checks passed; runner exit 0 observed | Full unchanged single-disk chain: 128-byte boot reference, 40 MiB + 333-byte exact-hash installation and execution, cold persisted execution, corrupted-source rejection before installation, sparse u64 ELF reads above 4 GiB from disk above 2 TiB, and out-of-bounds rejection before kernel entry. |
| VMA capacity | 5 passed | Actual 512/1024 query, strict requests, cross-page read-only output atomicity, aliases/bounds, hidden/decommit/recommit/W+X, fragmentation rollback, split/merge and recovery. The first H3 run passed. |
| FD native/GNU | 4 executions passed | Each libc family twice; 508 distinct files through FD 511, query 512, exhaustion protection before O_TRUNC, aliases/CLOEXEC, reuse and offline samples. |
| GNU pthread | 4 executions passed | Two extended executions of three 128-thread rounds each, plus legacy join and detached/TSD checks. |
| Dynamic ELF host | 78 passed | Fresh fixtures; 39 ordinary and 39 ASan/UBSan cases including large closure and producer length negatives. |
| Dynamic ELF guest | 3 passed | Large pinned closure, exact mappings/BSS/RX, release/reuse and real read-only/NX faults. |
| Memory/display | Both profiles passed | The same expanded ATA ISO at 1 GiB and 5 GiB, a real physical page at 4 GiB in the larger guest, 23 display checks per profile, exact framebuffer bytes and precise recovery. |
| VM2/VM3 | 27 passed | The original default-probe scope: pages 9, foundation pins/continuations 10, lifecycle 3 and native/newlib libc 5. |
| Block backends | 13 checks, 8 boots passed | ATA 3, modern Virtio 5 and transitional-modern Virtio 5, including exact 8,193-byte cold/offline readback and both Virtio read-only whole-disk hashes. |

All four FD executions and four GNU thread executions return exactly to the
newly observed H3 baseline `(free_pages=129339, tasks=3, completions=1)`.
The VMA and dynamic-reader guests independently report that baseline and exact
recovery. The default VM probe independently recovers `(129456, 4, 1)`;
its final foundation idle case intentionally removes a demo and restores
`(129478, 3, 1)`. Memory/display restores `(260275, 3, 1)` at 1 GiB and
`(1307763, 3, 1)` at 5 GiB. These values are read from the new H3 reports even
where they match H2.

GNU thread checks cover guard attributes and stack placement. Real hardware
guard faults and native forced cancellation have their own earlier F06
qualification; they are not attributed to this GNU run. `pthread_cancel`
explicitly returns the current `ENOTSUP`. The dynamic-reader guest uses the
bounded interpreter/bootstrap fixture, without claiming GNU dynamic-linker
qualification. VM3 libc uses native/newlib; FD and pthread explicitly use the
fresh verified GNU static SDK.

## Preserved H3 execution interruption

The agent running the first H3 streamed execution was reported interrupted.
When resumed, its execution session returned `Unknown process id`; the SDK
launcher uses `bwrap --die-with-parent`. The driver retained only its boot
reference and initial source-hash messages. There was no final `report.json`,
no closed serial log and no observed process exit code. This is an incomplete
execution, not a measured natural 900-second timeout or a guest success.

[The interruption receipt](final_streamed_virtio_guest_v3_interruption.json)
records the six existing original files, their hashes and available metadata,
with the exit code explicitly null. No missing output was reconstructed.
[The binding recheck](h3_interrupted_binding_verification.json) reverified all
three systems, native SDKs and the fresh GNU/terminal SDK against unchanged
H3 source. The complete original runner was then started with the same system,
SDK, payload and timeout in `build/final_streamed_virtio_guest_v3_retry`.
The retry completed all six checks, with exit code 0 explicitly observed by
the agent consuming its execution session. [The completion receipt](h3_streamed_retry_execution.json)
records that observation; the original interrupted attempt retains a null
exit code and no fabricated final report or serial.

## Complete streamed retry

[streamed_report.json](streamed_report.json) records the complete retry from
`build/final_streamed_virtio_guest_v3_retry`, using modern Virtio instance 49
and system build `49749d3cc927b568`. No negative-only shortcut was used.
The original 900-second installation expectation, 41,943,373-byte input,
test entry point and assertions remained unchanged.

The installed file's full SHA-256 was
`6e21e11d5e3f6dc31e34cd8f14dbf1a50e45d068af4b31cc8cac54205ef7b80b`. The initial installation and the subsequent
cold boot each executed the persisted file and matched that same complete
digest in an offline read-only export. Both preserved the boot-prefix hash
`44fbeef54fff37e5cc81d4baef780a9aa0921538aa2815ff874136b939364c26`. A fresh disk with a changed source was
rejected before an installed target was created.

The sparse loader fixture placed its kernel source at byte
`3298534883328` (3 TiB) and its program headers at source-relative
byte `4294967360`, above 4 GiB. The actual loader reached
the kernel with valid complete boot information. Moving a segment outside
the declared source length then produced the expected boot rejection before
kernel entry. Sparse holes were not read or hashed as a multi-TiB image;
the report binds the real header, loader and shifted extents individually.
These results do not qualify FAT32 files above 4 GiB, physical disks of that
capacity, kernel relocation or UEFI.

## Reproduction

Use the pinned XOS toolchain and the final H3-equivalent public source.
Every output directory must be fresh. The archive variable refers to the
recorded authenticated glibc 2.44 archive:

```sh
python3 scripts/build.py --output-dir build/final_system_extended_v3 --descriptor-capacity 512 --vma-anonymous-capacity 512 --vma-other-capacity 1024
python3 scripts/build.py --output-dir build/final_system_vmprobe_v3 --vm1-probe
python3 scripts/build.py --output-dir build/final_system_virtio49_v3 --virtio-block-instance 49 --descriptor-capacity 512 --vma-anonymous-capacity 512 --vma-other-capacity 1024
python3 scripts/build_glibc_sdk.py --archive "${XOS_GLIBC_ARCHIVE}" --output build/final_glibc_extended_v3 --jobs 2 --descriptor-capacity 512 --vma-anonymous-capacity 512 --vma-other-capacity 1024
export XOS_QMP_TRANSPORT=pipe
python3 tests/streamed_boot_guest.py --system build/final_system_virtio49_v3 --backend virtio --output build/final_streamed_virtio_guest_v3_retry
python3 tests/foundation_vma_capacity_guest.py --system build/final_system_extended_v3 --output build/final_vma_capacity_guest_v3
python3 tests/foundation_fd_capacity_guest.py --system build/final_system_extended_v3 --glibc-sdk build/final_glibc_extended_v3 --output build/final_fd_capacity_guest_v3
python3 tests/extended_threads_guest.py --system-build build/final_system_extended_v3 --glibc-build build/final_glibc_extended_v3 --output build/final_extended_threads_guest_v3
python3 tests/dynamic_closure_host.py --output build/final_dynamic_closure_host_v3
python3 tests/foundation_dynamic_reader_guest.py --system build/final_system_extended_v3 --fixture-build build/final_dynamic_closure_host_v3 --output build/final_dynamic_reader_guest_v3
```

The prefixed memory, VM and block READMEs record their original fixed-scope
commands. After all target processes exited, the source/system/native-SDK and
GNU/terminal inputs and artifacts were checked again.
[final_binding_verification.json](final_binding_verification.json) retains
that check, the exact six-check streamed outcome, the report digest and the
separate observed completion receipt.

## Public GPG identity redaction

Automatic publication review rejected unnecessary signer UID identity metadata
in the new GPG evidence. The two public copies now replace the quoted UID
payloads and the `GOODSIG` UID field with `[SIGNER_UID_REDACTED]`. These are
explicit identity-redacted public derivatives. All bytes outside those fields
remain unchanged, including signature-status words, full fingerprints, key
IDs, timestamps, warnings and line structure. No failure state is removed or
reclassified.

[gpg_identity_redaction.json](gpg_identity_redaction.json) records field locations,
original and public sizes/SHA-256, the retained signature identifiers and the
inspection scope. The original SDK/build logs retain their original bytes.
The verification JSON and the immutable SDK manifests remain unchanged: their
evidence hashes still bind those original logs, while `original_hashes.json`
records the separate hashes of the redacted public copies. All 13 previously
exported gzip files are unchanged.

The independent H3 source audit now explicitly amends its two public-copy
records and preserves the earlier audit digest in a revision note. The
84/85 protection result is stated precisely; the original protection snapshot
was not rewritten to pretend the amended audit was unchanged. This publication
revision changes no source, SDK artifact, guest result, H1/H2 report or
qualification boundary.

## Evidence structure and boundaries

The H3 package has one flat [manifest.json](manifest.json), covering every
other leaf in this directory and no other report directory. `original_hashes.json` records original and
public bytes for the capacity/thread/ELF/streamed runs, build receipts and
SDK logs. `original_run_bindings.json` retains original run inventories and
executable bindings. Memory, VM and block records use their own prefixed
original-binding leaves under the same root. No generated executable, ISO or
large disk is claimed as a published package leaf.

Serial logs keep original bytes and line endings. Command-bearing reports
and logs substitute documented XOS parameters for host-specific paths only;
results, checks and digest values are not rewritten. Full receipts and large
build logs use deterministic gzip after that transformation. The public path
scanner checks compressed contents as well as plain files. H1, H2 and all
earlier module reports retain separate, unchanged outcomes and identities.

[packaging_preservation.json](packaging_preservation.json) retains the original
85-file packaging snapshot. After the identity-redaction revision, 84/85
protected files remain byte/size/mode identical, including all 11 memory,
61 VM/block files, 13 gzip files and the public source mapping. The one explicit
exception is the independent H3 source audit, amended to identify the two new
public GPG derivatives. Its old and new identities remain separately recorded. The full repository manifest checker
still reports exactly the 19 pre-existing failures from the saved baseline;
[repository_manifest_comparison.json](repository_manifest_comparison.json)
records the exact comparison. The new H3 directory's flat manifest is valid;
this is not a claim that every historical repository manifest passes.

This is the same combined scope as the previous candidates. Physical hardware,
real cloud instances, UEFI, SMP, long-term stress, NVMe, IOMMU/untrusted DMA,
power-loss atomicity, hotplug and online resize remain unqualified. The full
4,096-position VM2 sweep, fresh C++ threading SDK, Qt VM3, dedicated COW2
parent-exit-before-child-write case, GNU shared online loading with 128 threads
and a combined repeat of standalone 64-process exhaustion were not run. This
package does not claim complete V1–V7 VM or GNU dynamic-loader qualification.

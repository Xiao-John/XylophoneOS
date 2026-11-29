# Firmware RAM allocation and unified virtual memory ownership

> 下述原记录保留组件阶段的源码、测试和待办语境；最终整合结果见本文末尾及[整合验收](4fa47c5e_foundation_integration_acceptance.md)。

## Scope and findings

F01/F07 on base `8165dce04fdf425566a6100fbd8fc2df49624188`. The original
allocator owned two fixed 512 MiB bitmaps and one reference array; page-table,
copy, stack and GPU paths dereferenced physical numbers directly. Simply lifting
that constant would index past a single page directory and overlap user VA.
The existing anonymous interval table did not describe image, heap, thread,
shared-grant or device ownership.

## F01 implementation

Dense firmware-bank metadata replaces fixed PFN-indexed arrays. Bootstrap builds
an exact RAM-only supervisor NX upper-half map, preserves low loader mappings,
and gives kernel text/rodata read-only aliases. All physical consumers migrate
to explicit conversion. Kernel metadata blocks and DMA32 allocation have separate
interfaces; MMIO exclusion uses actual firmware RAM rather than the former cap.
The 64 GiB profile budget is intersected with CPU physical width and documented
separately from discovered memory capacity. See [contract](../contracts/physical_memory.md).

## Validation

PASS: production allocator host fixture (high sparse banks, holes/reservations,
zeroing, references, release/contiguous rollback, DMA32 exhaustion and clipping).
PASS: production direct-map table walk (4 KiB edges, 2 MiB interior, no hole/ACPI
mapping, supervisor NX, kernel read-only aliases, >4 GiB and clipping).
Commands: `python3 tests/foundation_memory_host.py`; repeat with `--sanitize`
for undefined-behavior instrumentation. Existing VM1 randomized interval test is
also being kept as the compatibility gate for the F07 follow-up.

Guest build/QEMU and the combined boot/process/storage regression are delegated
to the root integration worktree; they are **not claimed by this host receipt**.
The kernel emits a source-bound high-page self-check marker so the integration
run can distinguish a real >512 MiB allocation from a low-memory skip.

## Integration boundaries

Boot-info v1/v2 wire layouts and syscall numbers remain unchanged. Root owns the
loader, payload validation and main-entry payload conversion. Storage owns PCI
BAR validation and device VMA callbacks. Capacity owns task/thread slot storage.
No `docs/state.md` edit or independent remote write is part of this work.

## F07 implementation and discovered baseline repair

`core/vm_areas.hpp` now backs actual process image/heap/main-stack/TLS/startup,
worker TLS/stack/guard, anonymous, shared-grant and device/DMA admission. The
existing anonymous facade keeps the public arena, wire and 256-fragment limit;
other owners have an explicit 512-record metadata budget. Page/protection state,
owner keys, fork thread-key rebinding, exec map swap and teardown are covered.
Full-table changes merge before budget evaluation. Async anonymous publication
preserves live nonanonymous state, including forced device revocation while it
yields. The authenticated display copyout also uses the physical conversion (a final
full-tree audit found its old raw cast in the included adapter). User-table
pruning accepts the device arena, with a three-level
allocation-failure kernel regression.

The base ABI header, SDK, registry and grant-release fixture required action24,
but the kernel had no dispatch/preflight implementation. This baseline was
**inconsistent**, not a passing release. The root authorized completing the
already-registered holder-local implementation as part of F07. It now keeps
foreign holders, original owner/budget attribution, stale-handle rejection and
final-reference reclamation; legacy feature queries retain mask 0x1f and flag2
opts into 0x3f. The existing grant-release guest `fragments` case now requires
successful exact shared-owner release with a full anonymous table, replacing its
old expectation that a shared mapping must split a merged anonymous interval.

## F07 validation

PASS: `tests/foundation_vma_host.py` runs extracted production lifecycle,
production VMA and production physical reference code, including injected heap
allocation/map rollback, full-table shrink, thread/image/guard collision,
wrong owner, device teardown, anonymous hidden/decommitted states, fork/exec,
fragment exhaustion, forced device revoke during publication, holder-local
release and final backing/counter recovery.

PASS: the same fixture under ASan/UBSan. LeakSanitizer initially failed because
this executor runs under ptrace; only leak detection is disabled for the rerun,
with ownership recovery independently asserted. PASS: unchanged VM1 20,000-step
differential test. PASS: `tests/ipc_v1_grant_lifecycle_host_test.py`, 7 scenarios
under eager and COW profiles. PASS: complete tasks, paging and self-check source
under strict freestanding syntax flags, using the integration build's generated
headers. No separate AArch64 compiler was available in this executor; this
receipt does not claim that compile gate.

Guest integration remains root-owned. The self-check now emits independent
`minimum=0x20000000` and `minimum=0x100000000` high-page pass/skip records with exact
physical addresses and restored counts. Recommended guest runs are public VM3
lifecycle/threaded suites and the updated grant-release suite on the final
combined image; those results must bind its source/image manifest.

## Repeatable combined memory/display guest runner

`tests/foundation_memory_guest.py --system <build-directory> --output <new-directory>`
serially boots the exact same ISO with 1 GiB and 5 GiB RAM. Both profiles require
the >=512 MiB physical-page check; the >=4 GiB check must explicitly skip at
1 GiB and pass with an aligned high physical address at 5 GiB. The actual guest
build ID and complete VM self-check are mandatory. Missing, duplicate, failed
or unexpected pass/skip markers are rejected.

Each boot starts the real display service, runs `gfxdemo check` through a full
800x600 and 12x12 dirty present, verifies all 1,920,000 framebuffer bytes via QMP,
and checks exact client and service resource recovery. No unexpected guest fault
is accepted. Full source-set and artifact hashes are verified before and after
the matrix; adding this runner requires rebuilding the system manifest. Raw
serial/QEMU logs, pixels and a semantic report are covered by one flat root
`manifest.json`, which also records the external system/tool bindings.

Host validation: `python3 tests/foundation_memory_guest_host.py` rejects stale
sources, changed artifacts, low/unaligned physical pages, duplicate boots,
missing/failed checks and incorrect profile skips; it also checks the pixel
fixture and the repository's actual flat-manifest verifier. Python syntax/help
checks are independent of QEMU. This commit does **not** claim guest execution;
the root integration worktree owns the serialized build and guest run.

## Review correction: grant teardown versus prepared page tables

Independent review reproduced a real kernel-stop path: `finish_task` revoked a
shared-grant leaf before cancelling an anonymous transaction in its publishing
phase. If that leaf was the last installed page in the prepared branch, pruning
freed its PT/PD/PDPT and the following staged install stopped the kernel. The
earlier VMA host fixture used a simulated page table and did not cover this
interaction; its passing result did not establish this ordering was safe.

IPC revocation now follows the active-continuation gate. Closing/cancellation
and immediate device stop remain active, and final IPC teardown runs after the
scheduler finishes rollback or publication. The added production-page-table
fixture extracts the real VM step, grant mapping removal and full `finish_task`.
It covers cancellation before the first published page, partial publication,
partial preparation, repeated termination, backing references and exact final
physical-page recovery. Normal and ASan/UBSan executions pass. A negative control
with the previous revoke ordering is rejected by the same regression. Strict
freestanding `tasks.cpp` syntax also passes; guest validation remains root-owned.

## Combined capacity integration host checks

On the combined F01/F07 + dynamic capacity source, the production physical
allocator/direct-map fixtures pass normally and under UBSan. VMA lifecycle,
real-page-table continuation teardown and the 20,000-step anonymous differential
fixture pass normally and under ASan/UBSan. Their narrow explicit host record
arrays continue to use the production `slot_index` call sites; dynamic object
allocation/capacity exhaustion is covered by the separate capacity fixtures.

The IPC grant fixture initially rejected the new dynamic completion declaration
and missing host `free_completion`. It now declares its intentionally small
completion pool explicitly, supplies its allocation-boundary stub, and uses
noncontiguous global `primary_thread_slot` identities instead of task-index
arithmetic. All seven preflight/fork-admission scenarios pass for eager and COW,
normally and under ASan/UBSan. The files-service boundary still stops actual fork
allocation; this host result does not claim a guest fork execution.

The real earlier integration serial also exposed an overly strict guest-runner
fault check: the built-in PID/TID 5 isolation probe deliberately faults before
the first supervisor prompt. The runner now accepts only one exact vector-14
record with its registered probe identity, instruction and fault addresses in
that startup window. Other identities, addresses, vectors, duplicate/missing
creation records, repeated or late faults and panics fail. Six host test groups
pass, including 15 negative variations of this exception; the actual earlier
serial is accepted with exactly one expected probe fault. No new QEMU run is
claimed by these host corrections.


## 2026-11-29 整合验收完成

当前整合源码通过 1G/5G 高内存与显示检查、VM2 默认 9 项、VM3 的 3 项以及 grant
9 类 × 3 轮真实客体检查。5G profile 实际分配到 4 GiB 物理地址；两个显示 profile
各验证 1,920,000 字节并恢复精确余额。匿名 publishing/取消、保护 fault、fork/exec
回滚均保留独立镜像和回执；没有将 64 GiB 地址预算写成实测 RAM。

最终运行源码为 `86537d8c9555dd1901fe2ca9056b9a2d1106696a`。镜像身份、公开证据、
宿主范围、失败记录和重现命令统一见[整合验收](4fa47c5e_foundation_integration_acceptance.md)。

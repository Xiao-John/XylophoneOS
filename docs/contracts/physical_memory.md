# Firmware RAM and kernel physical access

## Mechanism and authority

F01 consumes the normalized `boot_info` memory map. Firmware collection and
validation stay in the loader; no E820/UEFI structure enters the generic allocator.
A page is eligible only inside a wholly page-aligned `usable` interval. Low loader
RAM, the complete kernel memory image (including BSS/bootstrap tables), the boot
payload, and allocator metadata are reserved before publishing free pages.
The BIOS loader canonicalizes translated firmware entries before destination
admission: it sorts interval boundaries, subtracts every nonusable overlap from
usable RAM, merges adjacent equal kinds and leaves holes absent. Conflicting
nonusable types use the larger normalized kind (bad, NVS, reclaim, reserved),
which never makes a reserved page usable. Raw maps and the canonical result each
have a 64-record budget; an output split exceeding that budget fails before any
kernel/module write. Zero lengths, invalid attributes/types and 64-bit endpoint
overflow fail closed. The kernel still rejects noncanonical overlapping input.
Holes, ACPI memory, bad memory, and firmware reservations never become allocations.

The current x86-64 profile has a **64 GiB physical-address budget**, intersected
with CPUID physical-address width. This is an implementation budget, not firmware
capacity. `memory_status().usable_bytes` reports usable firmware bytes;
`managed_bytes` and `total_pages` count only clipped, page-aligned usable banks
above the loader reservation, including their explicit kernel/payload/metadata
reservations. `high_address` is a physical high-water address and can include
holes below it; it is not a byte-capacity statistic.

Two allocation bitmaps and user reference counts use dense bank-relative indexes.
A sparse bank above 4 GiB does not allocate descriptors for the hole below it.
Metadata costs two bits plus four bytes per managed page, rounded to pages.
Boot first looks for one suitable extent, preserving the existing placement when
it fits. Otherwise a bounded plan combines page-aligned gaps across RAM banks,
using gaps above the DMA32 boundary first. Kernel and payload pages are excluded
from the plan. The extent directory is bounded by normalized regions plus the
three boundaries introduced by the two boot reservations and DMA32 split. A
complete plan precedes zeroing or marking any extent reserved. Insufficient
total space publishes no free pages. Logical metadata offsets remain dense
across extents. The selected pages stay reserved for the kernel lifetime.
There are at most 64 normalized firmware regions;
there is no implicit reclaim of firmware, payload, or kernel pages.

## Virtual access and isolation

Physical numbers are never dereferenced as pointers. `physical_pointer` accesses
known RAM through a shared supervisor-only upper-half direct map. It does not
validate arbitrary input and must not be used with a userspace pointer or MMIO.
`physical_address` reverses that conversion for kernel-owned RAM pointers and
supports bootstrap identity addresses while constructing the map.

The x86 four-level profile uses PML4 entry 256, starting at
`0xffff800000000000`. Every direct-map entry is supervisor-only and NX. Kernel
text/rodata also have read-only direct-map aliases. The loader's low mappings
remain unchanged; adding RAM never expands an identity mapping into user VA.
Each process shares the upper mapping and the existing low kernel mapping.
Address-space retirement frees only process-owned lower-half tables.

Aligned, wholly usable 2 MiB ranges use large leaves. Region edges and kernel
read-only boundaries use 4 KiB leaves; reserved holes are not rounded into RAM.
Bootstrap metadata is 64 page directories plus one PDPT and at most 130 edge page
tables, all kernel-image storage. This is bounded independently of free RAM and
requires no recursively available allocator.

These are x86 profile choices, not portable core assumptions. Intel's System
Programming Guide describes four-level canonical addresses, MAXPHYADDR, 2 MiB
leaf alignment, and the U/S and XD permission checks (Volume 3, chapter 5):
<https://cdrdv2-public.intel.com/922486/325384-092-sdm-vol-3abcd.pdf>.

## Allocation, rollback and devices

All allocation APIs zero pages before returning them. A failed allocation leaves
ownership counters and the caller's output unchanged. `allocate_page_in_range`
accepts page-aligned physical placement bounds. Kernel metadata blocks use
`allocate_kernel_pages` / `release_kernel_pages`; release preflights the complete
block, including user references, before freeing anything. Callers remain
responsible for their own explicit object budgets and exact block ownership.

Single-page search intersects the physical bounds with the managed RAM banks,
then scans the resulting dense bitmap range by word. It keeps the existing
allocation hint and wrap order within the requested interval. A range wholly
inside a firmware hole is empty without a bitmap scan. The end bound remains
exclusive even when a bitmap word also covers free pages outside the interval.
Contiguous searches use the same bitmap words to check a candidate and skip
occupied runs. A block must still fit entirely in one bank, start at the
requested alignment, and stay below the allocation limit.

User data references are separate from kernel/page-table allocation. Retaining a
zero, reserved, freed, or overflowing reference fails. The final user release
returns the page; a kernel release cannot bypass live user references. Pages are
zeroed on allocation, not on free. The existing single-core interrupt-gate
serialization remains required; this change does not qualify SMP allocation.

The existing contiguous device allocation ABI is explicitly DMA32: every block
lies below 4 GiB, and high RAM cannot silently satisfy a low-address request.
Device/MMIO mapping checks reject **any** overlap with firmware RAM, including
partial overlap and ACPI/bad RAM. A RAM-capacity ceiling is not an MMIO lower
bound. BAR authorization and device reset-before-release remain separate device
contracts; the allocator does not grant device authority.

## File-pager pressure diagnostics

With supervisor process tracing enabled, `pager_complete_fault` emits at most
one `[pager-pressure]` record for each reply returning IPC `resources`. `pid` and
`generation` identify the waiting recipient; `provider` and `provider_generation`
identify the authenticated supplying process. These values come from the live
kernel records, not from the supply request. The record also carries `cause`,
`free_pages` and `domain`, with no virtual/physical address, fault token or file
identity. Output uses the existing best-effort debug trace.

- `process_limit` includes the recipient's staged page charges. `tree_budget`
  reports the rejecting domain returned by the same admission check; other
  causes report domain zero.
- `physical_data` means data allocation returned out-of-memory with zero free
  physical pages. Other data-allocation failures are `data_allocator`.
- `physical_table` means page-table allocation returned out-of-memory with zero
  free pages at that allocation. `table_allocator` is the same allocation
  failure with available pages. The existing `vm_prepare_page_in` failure output
  captures this count before its internal pruning restores temporary tables.
- `table_state` covers other table-preparation or leaf-publication failures;
  its count is sampled before caller rollback. `grant_reference` identifies a
  failed retain of existing grant backing and does not imply physical shortage.

The existing error result, rollback, live-token retry and deadline precedence
are unchanged. A failure which completes as an expired fault reports the
existing timeout/stale-token outcome without a resource diagnostic. Success,
source/authority errors and disabled tracing emit no pressure record. A provider
retry is a separate attempt and may produce another record. These are rejection
samples, not occupancy peaks, cache-reclaim counts or new capacity reservations.

`tests/f20_pager_pressure_host.py` extracts the production records, pressure
helper and complete fault-supply function. It uses the production VMA map and
formatters while controlling allocator, page-table, clock, wake and debug-output
boundaries. It checks rejection identity/domain, allocation-site counts before
rollback, resource-error/token preservation, and silent success/timeout paths.
This host qualification does not establish guest pressure behavior.

## VM2 pressure diagnostics

When supervisor process tracing is enabled, VM2 page transactions emit at
most one `[vm2-pressure]` record per resource rejection. The record carries the
process ID, sys67 operation, cause, free physical pages at the failure, and the
rejecting sys87 domain ID (zero for other causes). This is a diagnostic; the
caller still gets the existing sys67 resource error.

- `process_limit` and `tree_budget` identify admission ceilings. The domain ID
  comes from the same check, including staged charges.
- `physical_data` and `physical_table` mean the physical free-page count was
  zero at the relevant allocation. Page-table failures sample before pruning
  intermediate allocations; a later status query can already show free pages.
- `workspace` identifies the contiguous transaction allocation. Free pages can
  be nonzero when the required number of adjacent pages is unavailable.
- `transaction_limit` identifies the transaction batch limit. `regions` covers
  virtual-area descriptor limits and an unmap range owned by another VMA kind.
  `table_state`, `data_allocator`, and `table_allocator`
  identify other failures at their respective stages. Probe-only injected
  failures with available pages have distinct `injected_data` / `injected_table`
  labels.

The current hard physical-pressure boundary is zero allocatable pages at the
allocation site. Anonymous `decommit` and `unmap` use a cursor in the existing
process record, with no temporary physical workspace. Explicit heap shrink and
process teardown also return pages under pressure. Recovery uses those existing
owners and does not select a victim or set aside a pool of general-purpose pages.
Contiguous allocation pressure is diagnosed separately. A soft watermark for
cache eviction needs an actual reclaimable cache and a measured working set.

The native file-page provider reclaims its own optional FIFO cache after an
actual `pager_supply` resource rejection. A copied cold fault can require one
data page and up to three missing page-table pages; releasing only one cache
page is not enough for every fault. The provider copies a cache hit into its
existing scratch page before reclaim, then retries after each successful cache
decommit, up to its eight existing cache pages. Every retry keeps the original
fault token and absolute deadline. The deadline is checked before and after
decommit, which may suspend. Success, a non-resource reply, no remaining cache
page, a decommit failure or an expired/unreadable clock ends the loop.

This is bounded reclamation by a real owner, not a reservation of physical
pages. A competing allocator or a process/tree admission limit can still cause
failure. Existing cache statistics count successful pressure evictions and
remaining resident pages; they do not identify the kernel's rejection cause.

## Verification

`tests/firmware_memory_map_guest.py` executes the shared production real-mode
normalizer in QEMU, including unsorted/duplicate maps, nested nonusable overlays,
4 GiB carries, sparse high RAM, the last representable endpoint and both record
budgets. Its reference checks the complete canonical interval list; it does not
substitute a C++ model for the assembly that the three BIOS loaders call.

`tests/foundation_memory_host.py` runs the production allocator against a sparse
host RAM fixture and walks the production direct-map tables. Cases cover memory
above 512 MiB/4 GiB, exact holes, unaligned edges, high-bank metadata scaling,
CPU/profile clipping, single-page fragmented metadata and atomic shortage,
exhaustion, zeroing, duplicate releases, reference counts,
contiguous rollback, DMA32 exhaustion and NX/supervisor/read-only aliases.

`tests/f22_file_page_cache_host.py` extracts the production cache and fault
handler, using the real SDK VM/IPC wrappers with controlled syscall boundaries.
It models one data page plus up to three page-table pages, checks bounded cache
reclaim, preserves bytes when the hit itself is evicted, and stops on deadline,
clock, supply and decommit failures. This is host recovery evidence, not a guest
physical-memory-pressure qualification.

The kernel boot self-check independently attempts allocations at or above
512 MiB and 4 GiB, checks
read/write through the direct map and a supervisor NX mapping, then releases it
and compares counters. It reports `high_page=pass` with its minimum and physical address, or
`high_page=skip minimum=... reason=no_free_RAM_in_range`; a skip is not high-RAM evidence.
Guest validation must bind the built kernel/image and memory configuration to
serial output. Run existing VM/COW/thread/device lifecycle tests on the combined
boot/memory changes; host results alone do not claim guest qualification.

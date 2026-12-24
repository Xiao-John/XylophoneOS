# Unified process virtual memory areas

F07 makes one process-owned address map the admission and lifetime record for
all existing user mapping classes. `sys_vm` 67 retains its existing 64-byte
request and operations 0–5. The explicit operation 6 capacity query below adds
a separate versioned output; mapping operations still use the existing anonymous arena.
Image construction, heap, threads, IPC grants and devices retain their own
kernel-authenticated authorities. A shared implementation does not grant one
interface permission to change another interface's mappings.

## Why the kernel owns this mechanism

Only the kernel can serialize virtual ownership with page-table publication,
pins, address-space replacement and physical references. A userspace service
cannot safely arbitrate those changes or revoke CPU access. ELF placement,
allocator policy, thread runtimes and device drivers remain in userspace; the
kernel map records the ranges and rights admitted by their existing interfaces.
The implementation uses generic intervals and types in `core/vm_areas.hpp`;
architecture page-table format remains in `arch/x86_64/paging.cpp`.

## Records, authority and budgets

Each record contains half-open page-aligned bounds, mapping class, a
kernel-assigned owner key, logical protection (NONE/R/RW/RX), and committed state.
Records are sorted and nonoverlapping. Adjacent records merge only when class,
owner, protection and committed state all match. Logical RW remains RW when a
COW page's hardware PTE is temporarily read-only; physical references and COW
publication still belong to the page-table layer.

| Mapping class | Admission authority and record lifetime |
|---|---|
| Image | Existing authorized parent/image constructor; records retire with its address space. |
| Heap | Current process's existing heap-break operation; the fixed heap window remains reserved while committed suffixes grow and shrink. |
| Main stack, TLS, startup | Existing process profile and constructor; reserved windows can contain uncommitted pages. |
| Worker stack, TLS, guard | Existing thread prepare; owner key is the kernel TID. The entire gap between TLS and stack is a noncommitted guard. Abort/reap removes that TID's records. |
| Anonymous | Current process's sys67 reservation; no user-supplied physical address, owner key, PID or CR3. |
| Shared grant | Existing grant handle rights and holder PID; the kernel map ID is the owner key. Neighboring anonymous ranges cannot absorb it. |
| Execution domain | [Dedicated source and views](mwh_shared_pages.md) use the binding as owner. `domain_backing` in the broker and `domain_read` or `domain_write` in the target retain independent page references. View kinds encode the write ceiling across protection changes. Ordinary VM release and fork cannot take ownership. |
| Read-only pager | An explicitly delegated endpoint binds one private range to a user-space provider. Only successful CPU fault completion commits a readable, non-executable page. Full-range removal uses sys67 operation 9. [Pager contract](file_pager_v1.md) |
| Device and DMA | Existing authorized device store; exact page records follow its map/unmap callbacks. The kernel address key prevents different handle mappings from being coalesced during teardown. |

The default anonymous budget remains **256 fragments**, at most 8 TiB reserved,
4 TiB per reservation and the original alignment/operation limits. Protection
and commitment boundaries count as fragments. Other classes default to an explicit
**512-record per-process budget**; records are metadata, not page credit. Device
pages count individually in that budget. Physical page limits, process-tree
budgets, device DMA limits and pin limits remain independent. Exhaustion fails
before publishing a new owner or physical mapping; it is not an architectural
address-space limit.

A pager mapping contributes its full length and one record to the other class
in the operation 6 snapshot. Only the installed pager pages contribute to
`other_committed_bytes`.

System, native SDK, threading SDK and glibc SDK builders accept
`--vma-anonymous-capacity` and `--vma-other-capacity`, independently in 32–4096.
The shared `XOS_VMA_ANONYMOUS_CAPACITY` and `XOS_VMA_OTHER_CAPACITY` policy macros
drive the production map storage and admission checks. A generated
`xos/resource_profile.h` binds both selected values into kernel and installed
SDK headers; conflicting compiler overrides fail compilation. The selected
values are part of the build identity and `resource_capacity.virtual_memory`
manifest. The glibc overlay carries matching headers. These are explicit build
policies, not a runtime caller's permission to enlarge a process's budget.
Small policies may reject images/threads requiring more metadata; large policies
consume larger owned metadata blocks and still fail cleanly on physical OOM.

`vma::map::find_gap` is the common placement primitive. Its caller supplies an
authorized half-open window, requested page length, power-of-two alignment and
optional hint. Every mapping class blocks placement. A usable aligned hint is
preferred; otherwise the first fitting aligned interval is returned. Checked
subtraction prevents wrapping the window/length/alignment calculation. Finding
a gap is read-only; admission still publishes through `insert` and its budget
and collision checks. Anonymous policy uses this primitive in its existing
arena. Other interfaces retain their authenticated compatibility windows. The
generic map covers the lower canonical user range through `1 << 47`; a fixed
legacy window is not a generic VMA implementation limit or new authority.

The legacy `anonymous_vm::reservations` name is a compatibility policy facade over
this map. Its public count/bytes/at/contains operations describe anonymous owners;
its internal `areas()` access is available only to kernel admission paths.
Per-process map storage is owned with the process companion object. Its class
size is bounded; it is never copied onto a 4 KiB kernel stack. One bounded,
shared staging array handles interval rewrites under existing single-core
serialization. This does not provide an SMP or reentrant map implementation.

## Explicit capacity query: sys67 operation 6

The native wrapper is `xos::sdk::vm_capacity(vm_capacity_info&)`; glibc installs
`<xos/vm.h>` with `xos_vm_capacity(struct xos_vm_capacity_info*)`. Both return the
native result without errno translation. A caller on an older kernel receives
`invalid` (-1) for the unknown operation and must handle that absence explicitly.
There is no fallback that invents current usage. The old operation 0 still
accepts only its original zero fields and returns 0; it is not reinterpreted.

The request must have version 1, size 64, operation 6, `address` pointing to an
eight-byte-aligned 128-byte output, and `length = 128`. Flags, alignment,
protection and all reserved fields must be zero. The second and third syscall
arguments remain zero. No old reserved bit/field acquires a hidden meaning.

| Output offset | Type/fields | Meaning |
|---:|---|---|
| 0 | u32 version, size | 1, 128 |
| 8 | u32 anonymous_limit, anonymous_used | Actual configured fragment ceiling and live anonymous record count |
| 16 | u32 other_limit, other_used | Actual configured ceiling and live count across all other owners |
| 24 | u64 page_size | 4096 |
| 32 | u64 arena_begin, arena_end | Anonymous compatibility window |
| 48 | u64 maximum_reservation, maximum_reserved | 4 TiB per reservation, 8 TiB total anonymous virtual ownership |
| 64 | u64 maximum_alignment, maximum_page_batch | 1 TiB alignment, 4096 pages per commit, protect or decommit |
| 80 | u64 anonymous_reserved_bytes, anonymous_committed_bytes | Actual anonymous bounds/backing state from the map |
| 96 | u64 other_reserved_bytes, other_committed_bytes | Corresponding sums across other mapping classes |
| 112 | u64 map_storage_bytes, reserved | Size of the production map object; reserved is zero |

Committed bytes include hidden PROT_NONE backing and do not count uncommitted
reservations. They are logical mapped bytes, not unique physical pages, page-table
bytes, free RAM or credit. COW/shared references may share physical storage.
`map_storage_bytes` excludes allocator rounding, physical references, page tables
and a separately owned active continuation. Admission totals and physical
allocator accounting remain distinct.

Input is copied before output preparation, so request/output aliasing is safe.
The complete writable output range is checked and all COW replacements prepared
before the first output byte is published. Invalid/readonly/unmapped output
returns `address` (-2) with no partial write; COW preparation OOM rolls back all
staged references and returns the VM `resources` (-4), not the process error
domain. Version/size/flags/reserved/length errors return `invalid` (-1).
Closing or active-continuation state returns `closing` (-8). The query is
synchronous under existing syscall serialization and does not retain a user
pointer or alter pins, VM ownership or page protection.

## Transactions and failure behavior

Image, heap and thread page construction claims the intended VMA first, then
allocates zeroed physical storage and installs the PTE. Allocation or mapping
failure restores the prior record, reference and counters. A worker reservation
that conflicts with an old image fails before attempting any unmap; cleanup may
only release that worker's own successful reservations and pages.

Heap shrink checks all pages and pins before changing its suffix. Interval
rewrites calculate and merge their final records before evaluating capacity.
Thus a full table can shrink a heap suffix that merges into its uncommitted tail;
it does not fail or panic because of a temporary split that would disappear.

Anonymous multi-page work keeps its existing bounded continuation and physical
staging/rollback. Pin and existing-PTE checks precede fragment admission; no new
physical page is allocated before the proposed area change fits its budget.
The VMA update publishes only when page work finishes. PROT_NONE preserves the
committed bit and backing reference of hidden pages; decommit clears both and
retains reservation ownership.

On the current SMP process-group scheduler, all multi-page continuations hold
an address-space identity/generation lease from before preparation until final
publication or rollback. Admission reserves the owner's local flush generation
and rejects remote residency before changing pages or VMA state. Foreign CPU
entry, mutation and retirement remain blocked across bounded scheduler yields.
The owner reloads its actual CR3 without remote mailbox admission, so a later
ACK timeout cannot split an already admitted VMA transaction. The lease uses
existing resource errors and no public ABI. Heap and thread construction and
reaping use the same owner-local admission; failed admission preserves all
owning records and charges. Fork also retains a lease for its building child.
See the [F24 VM publication record](../work_log/5b348a7e_f24_vm_local_publication.md).

Decommit and unmap keep their progress cursor in the already allocated process
record and can release pages at zero free physical pages. Preparation validates
the range, pins and fragment capacity, and counts the leaf mappings. Unmap
skips empty page-table branches and supports up to the existing 65,536-page
process limit in one operation, including hidden backing. Publication rescans
the validated range in bounded batches and updates only the affected live
anonymous intervals after removing the leaves. Each process has its own cursor,
so concurrent releases can take turns through the existing continuation
scheduler. The native loader and glibc rtld retain their batched decommit
fallback for kernels with the earlier 4096-mapped-page unmap limit.

Commit and protect preflight the affected anonymous interval using the existing
transient VMA scratch space. Their continuation retains staged physical data
pages and range information. Once all PTE work finishes, it applies the same
VMA change to the live interval. Only the owner can change its anonymous range,
and it stays frozen until completion. Changes to unrelated VMA owners, such as
forced device revocation, remain in effect throughout publication. IPC grant
close/release retains its affected-holder continuation preflight.

Forced process exit also preserves that ordering: the process is marked closing
and its active continuation is cancelled before IPC grant mappings are revoked.
Preparing work rolls back; publishing work drains to its commit boundary before
the scheduler re-enters final teardown. A grant leaf can share the page-table
branch containing prepared but unpublished anonymous pages, so early removal
could prune tables still needed by the continuation. Device authority is stopped
immediately; its separate arena does not share those anonymous page-table
branches. The closing process cannot resume user code while deferred teardown
is pending, and repeated termination preserves the first deferred outcome.

Fork copies the full map alongside its existing page snapshot and rebinds worker
stack/TLS/guard keys to the child thread identity. Device/shared mappings remain
subject to existing fork admission. Exec swaps the complete constructed map into
the retained process identity and retires the old map with the old address space;
it does not clear the new image's ownership. Exit clears the retired map after
its device/grant and page cleanup.

Empty user page-table pruning now applies to every canonical user arena,
including the device arena above the anonymous arena. Shared supervisor tables
remain protected. A failed device map can no longer leave an intermediate table
unreclaimed because the pruning helper accepted only anonymous addresses.

## Existing grant-release ABI repaired

The audited base already declared sys88 action 24, its SDK helper and opt-in
feature bit, but lacked the kernel release dispatch/preflight. Its feature query
also returned the new mask to legacy callers. This is a real baseline mismatch;
the historical grant-release evidence is not proof that this source had the
implementation.

F07 supplies the already-registered implementation. Only the calling holder's
mappings and selected handle are released after complete pin/continuation/owner
preflight. Other holders remain usable; the final reference reclaims backing
pages. Original `owner_pid` and `budget_mask` do not transfer or earn premature
credit. Flags 0/1 retain query mask `0x1f`; flags 2/3 opt into `0x3f`.
[The grant-release contract](ipc_grant_release.md) defines the unchanged wire and
error behavior. An exact grant-owned VMA can be released when all anonymous
fragment slots are used; it no longer needs to split an unrelated anonymous owner.

## Verification and remaining integration gate

`tests/foundation_vma_capacity_host.py --output NEW_DIR` exercises the production
map under 32/32, default 256/512, extended 512/1024 and maximum 4096/4096 budgets,
in ordinary and ASan/UBSan modes. Each runs a separate page-state reference model
for 24,000 randomized reserve/unmap/commit/protect/decommit and aligned-gap queries.
It checks exact classified exhaustion, final-merge admission at a full table,
split failure with unchanged state, live owner revocation/conflict during staged
publication, hidden commitment, canonical end bounds, C/C++ output layout and
generated profile/manifest agreement. It also runs the existing lifecycle gate
and the real-PTE COW output fixture. The latter injects failure on the second
cross-page query output replacement, checks both original references/content,
then tests successful isolation and a read-only trailing page.

`tests/foundation_vma_capacity_guest.py --system SYSTEM --output NEW_DIR` uses a
fully source-bound new system/SDK and compares the running kernel's limits with
its manifest. It exercises strict request and output errors, atomic read-only
tail rejection, output aliasing, hidden/decommitted/recommitted state, W+X refusal,
the actual full anonymous fragment budget, rollback, merging, splitting and
resource recovery. This gate is independent of a complete libc release or SMP
qualification. Record actual execution results in the module work log; merely
adding the entry point does not claim a guest pass.

`python3 tests/foundation_vma_host.py` compiles the production lifecycle functions
extracted from `tasks.cpp`, the production interval map and physical allocator.
The fixture substitutes only hardware page-table operations and process-budget
admission. It checks heap allocation/PTE rollback and exact counters, pin refusal,
full-table shrink, image/thread collisions, guard exclusion, wrong-thread owners,
device collision/retirement, hidden-page state, fork/exec map ownership, fragment
exhaustion, device revoke during anonymous publication, and holder-local release
with real allocator reference accounting. It also runs the existing VM1 20,000-
operation differential sequence unchanged.

`--sanitize` enables AddressSanitizer and UndefinedBehaviorSanitizer. LeakSanitizer
is disabled because this executor's ptrace environment cannot run it; explicit
physical/reference counter recovery is tested separately. The real close/fork
admission fixture (`tests/ipc_v1_grant_lifecycle_host_test.py`) runs eager and COW
profiles and checks full anonymous budgets, holder isolation, pin/continuation
errors and unchanged preflight state.

The kernel self-check injects failure in each of the three new table levels in
the device arena, prunes them and compares physical counts. It independently
attempts allocations at or above 512 MiB and 4 GiB, reporting pass or skip for
each actual RAM configuration. Combined guest validation must use the final
boot/memory/capacity/storage image and include the public VM lifecycle/thread
and grant-release guest suites. Host passes do not claim those guest results.

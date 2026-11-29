# Unified process virtual memory areas

F07 makes one process-owned address map the admission and lifetime record for
all existing user mapping classes. The wire ABI remains unchanged: `sys_vm` 67
operates only on the existing anonymous arena and its existing 64-byte request.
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
| Device and DMA | Existing authorized device store; exact page records follow its map/unmap callbacks. The kernel address key prevents different handle mappings from being coalesced during teardown. |

The existing anonymous budget remains **256 fragments**, at most 8 TiB reserved,
4 TiB per reservation and the original alignment/operation limits. Protection
and commitment boundaries count as fragments. Other classes share an explicit
**512-record per-process budget**; records are metadata, not page credit. Device
pages count individually in that budget. Physical page limits, process-tree
budgets, device DMA limits and pin limits remain independent. Exhaustion fails
before publishing a new owner or physical mapping; it is not an architectural
address-space limit.

The legacy `anonymous_vm::reservations` name is a compatibility policy facade over
this map. Its public count/bytes/at/contains operations describe anonymous owners;
its internal `areas()` access is available only to kernel admission paths.
Per-process map storage is owned with the process companion object. Its class
size is bounded; it is never copied onto a 4 KiB kernel stack. One bounded,
shared staging array handles interval rewrites under existing single-core
serialization. This does not provide an SMP or reentrant map implementation.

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

A continuation publishes **only its anonymous records**, merging them with live
nonanonymous owners. Another process may forcibly revoke a device while this
process yields; the eventual anonymous publication must not restore those
revoked device records from an old whole-map snapshot. IPC grant close/release
retains its existing affected-holder continuation preflight.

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

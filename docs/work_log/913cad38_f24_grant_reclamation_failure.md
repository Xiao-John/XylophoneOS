# F24: grant reclamation after failed TLB acknowledgement

Date: 2026-12-06. Author: Codex. Branch: `codex/f24-revoke-quarantine`.
Base: `edbde1b4dab7b68cb09dc1e0797252275df71e97` (runtime PR #592).

## Problem and chosen boundary

The real SMP paging layer can return a resource failure when a remote CPU does
not acknowledge an invalidation. Existing grant unmap/close/release and map
rollback treated page removal as infallible and halted on that result. Merely
returning an error after releasing an earlier alias would also violate the
grant release contract's mapping/handle atomicity.

This slice uses a two-phase selected-set detach. `vm_detach_page_in` removes and
acknowledges a leaf while retaining its empty page tables. Grant reclamation
first detaches every selected page, retaining all original data references and
metadata. If any detach fails, it reinstalls the earlier leaves in those same
tables without allocating or releasing a page. It then returns the existing
`resources` result. Only a successful ACK of the complete selected set permits
VMA removal, reference release, charge decrement and handle retirement.

The selection can be one mapping, all mappings of a holder/grant pair, all
holders of a grant, or every grant mapping of an exiting/replacing process.
This keeps global close and local release semantics intact. Exec performs its
fallible grant cleanup before replacing queues, address-space ownership or
image identity. A failed grant cleanup leaves the old image and original
mapping/handle set in place. Process reaping keeps the process and CR3 if grant
cleanup cannot complete; it does not clear the owning record and claim recovery.

A remote user access can fault during a temporary detach and then wait for the
kernel entry gate. The user-fault handler now rechecks effective present/user,
write and execute permissions before treating the earlier fault as fatal. A
restored, accessible PTE gets local invalidation and instruction retry. Reserved
bit and unsupported fault causes are excluded; read-only and NX violations do
not pass this recheck.

Failed unpublished map construction has no user-visible map ID to retry. It
now records the reserved span, the actually installed prefix, its original
map ID and pending cleanup before publication. A rollback failure retains that
record, its VMA and every remaining charge/reference. Scheduler reclamation
examines at most one pending record per pass and respects active pins and VM
continuations. Holder release/exit can also reconcile it. A failed rollback
does not overwrite a later mapping or silently lose an owning reference.

## Files and compatibility

Production changes are in `arch/x86_64/tasks.cpp`, `paging.cpp` and the internal
`xos/memory.hpp` declaration. The existing grant and SMP contracts now describe
the ACK failure boundary. No syscall, SDK wire structure, feature bit or error
number changes. Successful single-CPU behavior is preserved.

Device DMA/MMIO teardown belongs to F27 and is not changed in this slice.
Copyout and some VM continuation failure propagation remain for the following
module; neither this change nor the prior runtime claims those paths complete.

## Targeted checks actually run

```sh
python3 tests/foundation_vma_host.py --out "$XOS_F24_GRANT_OUTPUT" \
  --sanitize --case lifecycle
python3 tests/tlb_rendezvous_host.py --output "$XOS_F24_PAGING_OUTPUT" --sanitize
```

The first check extracts the production grant functions unchanged, uses the
real VMA map and allocator, and substitutes hosted leaf storage. ASan/UBSan
passed global-close failure after an earlier holder's detach, local-release
failure, intact rights/handles/references/charges after rollback, unpublished
prefix retention, bounded retry and exact resource recovery. Existing heap,
thread reservation and VMA ownership checks in that one lifecycle fixture also
passed. LeakSanitizer was disabled because the executor uses ptrace; address
and undefined-behavior sanitizers remained enabled.

The second check uses production paging and allocator code with ISA boundaries
replaced. Its existing retirement/timeout/mailbox groups passed under UBSan.
The added detach/restore case verifies that real page-table allocation and data
reference counts do not change and restoration needs no new table allocation.

`tasks.cpp` and `paging.cpp` also compiled with host GCC 14.2 using the repository
freestanding x86-64 warning flags, including `-Werror`, `-Wconversion`,
`-Wshadow`, `-mno-red-zone` and `-mgeneral-regs-only`, and the runtime build's
generated headers. These are object checks, not a new fixed-toolchain link or
guest qualification. No additional guest matrix was run; the prior PR's
1/2/4-vCPU results retain their original source boundary.

The foundation fixture now accepts an explicit `--case` to select the relevant
lifecycle group. Other older extraction fixtures still need mechanical
adaptation to the prior runtime's core-local accessors; those were not executed
or claimed green here. Next work is the remaining real copyout/continuation
failure paths, followed by that small adapter maintenance.

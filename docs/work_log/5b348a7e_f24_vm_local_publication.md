# F24: admit VM and copyout publication before side effects

Date: 2026-12-06. Author: Codex. Branch: `codex/f24-vm-failure-recovery`.
Base: `789c4cc9dab963d27df5817df26116ae7ee1be23` (grant recovery PR #594).

## Problem and completed behavior

The SMP paging layer can reject an invalidation when a remote CPU fails to ACK
or a bounded generation/mailbox resource is exhausted. Copyout must complete
all fallible preparation before consuming a queued message, pipe input or
other externally visible state. VM continuation publication similarly cannot
discover a new failure after publishing only part of its admitted range.
Replacing the existing invariant checks with late errno returns would violate
these transaction boundaries.

The runtime already places all threads of one process on one CPU and forbids
migration of an active VM continuation. This slice makes that ownership an
enforced paging admission condition. The production TLB registry reserves one
identity-bound, non-wrapping generation for an owner-local mutation lease. It
checks that no foreign CPU is resident, blocks foreign CR3 entry and mutation,
and prevents root retirement until the lease ends. Nested owner operations use
bounded depth; stale root identities or lease generations cannot end a later
lease. Only the existing independent CPU-offline proof can cancel an unavailable
owner's lease; a timeout cannot establish that proof.

Purely local invalidation now performs the real CR3 reload directly. It needs
no mailbox sequence and cannot wait for a remote ACK. A non-local invalidation
still uses the existing bounded mailbox/ACK path and retains backing on failure.
Admission failure uses existing resource errors before allocation/publication.

Production integration covers:

- Complete copyout write sets, including COW and lazy-page candidates. The lease
  is obtained after logical range validation and before staging allocations or
  queued-operation side effects, then returned after commit or rollback.
- All VM continuations from admission through their final publish/rollback
  batch. They remain schedulable in bounded batches while unrelated processes
  execute. Both fork parent and building child retain their own leases.
- COW write-fault publication, synchronous heap growth/shrink and thread
  preparation/abort. Thread cleanup keeps an unpublished dead reservation if
  removal cannot finish, instead of losing the record and its remaining charge.
- Worker reaping on the process's owner CPU. A foreign scheduler requests an
  owner reschedule; failed local admission retains stack/TLS ownership and
  accounting. Process destruction refuses an outstanding VM lease.
- Fresh-page installation and table preparation as well as replacement. They
  cannot bypass a foreign owner's lease by writing a previously absent PTE.

The internal `local_vm_update` and `local_vm_scope` add no syscall, SDK layout,
feature bit or error number. The current same-process single-CPU execution rule
is part of the proof; enabling concurrent execution of one root on several CPUs
requires a different publication admission protocol.

## Targeted verification actually run

```sh
python3 tests/cow_runtime_host_test.py --output "$XOS_F24_COW_OUTPUT" --sanitize
python3 tests/tlb_rendezvous_host.py --output "$XOS_F24_TLB_OUTPUT" --sanitize
python3 scripts/build.py --output-dir build/f24_vm_recovery
XOS_QMP_TRANSPORT=pipe python3 tests/smp_vm_recovery_guest.py \
  --system build/f24_vm_recovery --output build/f24_vm_recovery/guest
```

The two host drivers compile the real allocator and production page tables,
substituting ISA/direct-map boundaries. Both passed with UBSan and warning
errors. The COW driver retains its existing nine groups: real copyout OOM and
stale-token rollback, multi-range publication, lazy-page/COW credits, readonly
permissions, shared references, three generations, capacity and eager/COW
comparison. New cases reject a remote-resident root before allocation, block
foreign CR3 entry/protect/table preparation/install and retirement during a
live lease, then permit entry after commit with exact resource recovery.

The registry driver adds nested leases, reserved-generation reuse, stale end
rejection, blocked retirement and proof-bound offline cancellation, alongside
its existing real paging timeout/ACK/root-reuse tests. These are production
algorithm checks with hosted ISA boundaries, not hardware TLB evidence.

The complete ordinary system built and linked using the locked SDK: target
GCC 16.2.0, Binutils 2.47.20260726, NASM 3.02 and QEMU 11.1.3. Earlier strict
host object checks for tasks, paging and SMP also passed; the full fixed build
is the final exact-source compile evidence. Build output and guest logs are
isolated under `build/f24_vm_recovery`.

| Artifact or result | Value |
|---|---|
| Build ID | `61f4312c35fa643e` |
| Kernel bytes | `1096656` |
| ISO SHA-256 | `b787ae725b4954416b62c7525d81da95ac8afed38a7b30e082ee6b6de5b4226a` |
| Thread core ELF SHA-256 | `66fd1cc4beeb707bb763f63516ceb3fbb9fbf487b800646d394aec3d0c204d0c` |
| Ordinary COW probe source SHA-256 | `71fcec9bf2818dc7f5e6bee8c966e579f0d272950249b87c0309d5268d7eb4ce` |
| Ordinary COW probe ELF SHA-256 | `85c2b284258f01a94d6bc07e76f0f3e2cc851ccc0fdea3813ae3dd58db3bc64a` |
| Four-CPU idle resource baseline | free pages `129423`, tasks `3`, completions `1` |

One current-image four-CPU guest passed. All three APs reported ready and
entered user execution. The existing thread core probe covered prepare failure
rollback, private stack/TLS/FPU, timer preemption, join, detach, wait/timeout and
pins. The ordinary SDK probe exercised mprotect, two generations of fork,
intermediate parent exit, child COW writes, pipe copyout and munmap. Both exited
with code zero; after each, free pages, tasks and completions exactly matched
the baseline. The runner hashes every manifest source and artifact before boot
and compiles the COW probe with that system's SDK. It was added after the image
build, changes no production source, and records its own hash in the report.

Logs: `build/f24_vm_recovery/guest/report.json`, `smp_vm_serial.log` and
`smp_vm_qemu.log` in that guest directory. The runner is
`tests/smp_vm_recovery_guest.py`; it runs each existing probe once, without a
1/2/4-CPU repetition matrix.

## Remaining boundary and next work

This slice closes the known copyout/continuation late-failure gap under the
implemented process-group scheduler. It does not claim full mixed-load SMP
qualification, same-process parallel execution, forced CPU-stop injection or
bounded recovery from a kernel-gate owner that stops making progress. F27 owns
device DMA/MMIO teardown. Older extraction fixtures still require small
mechanical adapters for the already-shipped core-local scheduler accessors;
that compatibility maintenance is the next separate slice.

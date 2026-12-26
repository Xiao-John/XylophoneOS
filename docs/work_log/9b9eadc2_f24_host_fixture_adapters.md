# F24: keep existing production host fixtures compatible

Date: 2026-12-06. Author: Codex. Branch: `codex/f24-host-adapters`.
Base: `f96a3a5b928746239bb57c9898814709156a581f` (VM publication PR #598).

## Scope and changes

The preceding runtime replaced singleton scheduler access with per-CPU accessors,
added scheduler ownership fields, made grant/thread removal return status, and
introduced owner-local VM publication admission. Several older host extraction
fixtures still supplied the earlier names and hardware boundaries. Their compile
failures were fixture interface drift, not evidence of a kernel build failure.

This follow-up changes only test adapters and extraction signatures. Production
functions remain extracted unchanged, and existing behavior assertions remain
in place. The fixtures now bind `active_process`, `active_thread` and local
accounting to their selected hosted CPU, include scheduler record definitions,
use the new typed grant/thread removal signatures, and provide their explicit
single-CPU mapping/publication boundary. The wait fixture uses the actual wake
inbox for its hosted CPU. The kernel copyout fixture continues to compile the
real paging registry and allocator and now extracts the production wait-arm
helper used by its device syscall branch.

The consent fixture still has no grant mappings: its hosted detach boundary
asserts that none exist rather than simulating a successful mapped-page revoke.
The fork-admission fixture still stops at the files-service gate and aborts if
it unexpectedly reaches VM publication. These adapters do not claim AP, IPI,
hardware TLB or device DMA behavior. No kernel, SDK or ABI source changed.

## Checks actually run

Using host GCC 14.2, the following existing small drivers passed in ordinary
configuration after the adapters were updated:

```sh
python3 tests/foundation_vma_host.py --out "$XOS_F24_ADAPTER_OUTPUT/vma" --case lifecycle
python3 tests/foundation_vma_host.py --out "$XOS_F24_ADAPTER_OUTPUT/continuation" --case continuation_grant_teardown
python3 tests/ipc_v1_grant_lifecycle_host_test.py
python3 tests/ipc_v1_delegation_host_test.py --output "$XOS_F24_ADAPTER_OUTPUT/delegation"
python3 tests/kernel_copyout_host_test.py
python3 tests/kernel_process_wait_race_test.py --output "$XOS_F24_ADAPTER_OUTPUT/wait"
python3 tests/task_capacity_host.py --output "$XOS_F24_ADAPTER_OUTPUT/capacity"
python3 tests/observation_native_host.py --output "$XOS_F24_ADAPTER_OUTPUT/observe"
python3 tests/f23_pipe_objects_host.py
```

The grant-admission driver's existing default covers eager and COW admission
(seven scenarios each); the delegation driver passed its existing 34 scenarios.
Other results retain their original scope: VMA/grant rollback and reclamation,
real page-table continuation teardown, copyout OOM/queue preservation and error
translation, wait/deadline single completion, task/thread capacity, observation
authorization and pipe object lifetime. The capacity driver also compiled its
existing SDK wrapper and C public-header probe.

Initial compile checks exposed three further adapter omissions: the copyout
fixture's production wait-arm helper, the capacity fixture's pending-grant
cleanup boundary, and resetting the consent fixture's newly extracted pager
binding counter. They were corrected and those drivers were rerun successfully;
the earlier copyout and consent failure logs remain in the scoped build output.

No guest, sanitizer repetition, negative-control run or unrelated acceptance
matrix was added. The exact-source full build and four-CPU thread/VM results
remain those of PR #598 and its work log; this test-only change does not relabel
them as a new execution. The build/guest lease remained free for the other
parallel modules throughout this follow-up.

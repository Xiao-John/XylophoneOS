# F05 process capacity host verification

The ordinary and ASan/UBSan executions each passed ten production-code groups,
plus the native SDK response-compatibility fixture and C public-header compile.
The allocator and privileged boundary are simulated; this is not a guest result.

The two logs retain the exact emitted test output. The report is a portable
summary derived from the local run records; host compiler paths are omitted.
Source hashes in the root manifest bind both executions to their actual inputs.
The owned-allocation ledger is empty after lifecycle tests. LeakSanitizer was
not run; it is not implied by the address/undefined sanitizer result.

Guest full-capacity admission, overflow rejection, stale-PID rejection and
exact reclamation are implemented as checks in `task_capacity_probe.cpp` and
must receive their own source/system/SDK-bound result before being marked passed.

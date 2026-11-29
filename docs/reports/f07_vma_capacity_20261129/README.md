# F07 configured VMA qualification

The full 512/1024 system built from local commit
`4c7394abdb2cee3dfebbc7969d29fc741fac38a6` (tree
`28d9de38fdd47cd2734171992d9069e7205effbe`) passed the real sys67 guest gate
on 2026-11-29. Build ID: `81646bb01a37334b`.

The five guest checks cover running limits matching both the build manifest and
the macros compiled from the installed SDK; legacy info and ten strict format
negative controls; atomic rejection of a cross-page output with a read-only
tail, pointer bounds/alignment and request/output aliasing; hidden/decommit/
zeroed-recommit state and W+X denial; and actual exhaustion of all 512 anonymous
fragments with failure rollback, merging at capacity, splitting and recovery.
The kernel and SDK policy headers are identical. The complete probe exits 0 and
the external supervisor resources return to `[129452, 3, 1]`.

The host gate passed 24 logged stages with GCC/G++ 14.2.0. Four real compiled
policies (32/32, 256/512, 512/1024 and 4096/4096), in ordinary and ASan/UBSan
modes, completed 192,000 independent page-model/interval/gap operations. The
production lifecycle suite adds its existing 20,000-operation VM1 sequence,
pin/owner/continuation/grant checks and physical rollback. Real page-table COW
output tests cover second-page OOM, read-only tail, parent/child isolation and
physical reference recovery. Header/manifest consistency, the C query helper,
profile conflict/invalid-input rejection and private FAT tool snapshots/cache
invalidation also passed. LeakSanitizer was disabled, not declared passed.

## Retained failures

The first system built successfully, but guest disk preparation failed because
the private FAT compiler snapshot omitted the new resource profile include.
`setup_failure_*` preserves that report and compiler trace; QEMU had not started.
The fix snapshots/hashes the dependency in both FAT tools and ships it in the
devkit source closure, with two cache regressions.

The next guest completed every internal probe check and printed its success
line/exit 0. Its runner erroneously passed a short marker to a helper requiring
an exact complete line, and stopped before the external resource check.
`marker_failure_*` preserves that failed report, original serial and driver
trace. The corrected runner constructs the whole expected marker from the bound
policy. A new complete system was built for the final passing run; neither
failure report nor old system manifest was relabeled.

## Public derivatives and exact bindings

Serial logs, query compile log, QEMU diagnostics and profile headers preserve
their captured bytes. JSON receipts, build log, compiler/cache logs and failure
driver traces are derived versions with source/tool/temp paths replaced by the
`${XOS_*}` parameters in `original_hashes.json`. Source and artifact digests,
outcomes, fault details and resource counts are unchanged. The gzip contains
the path-parameterized full system receipt. Original receipt/binary SHA-256
values remain in the ledger; originals remain under the stated relative build
paths. Probe, system, SDK and host binaries are not duplicated in Git.
`manifest.json` indexes every published file from this one directory.

The runtime policy is 512 anonymous/1024 other records; defaults remain 256/512.
This is single-core mechanism qualification, not SMP, arbitrary file mmap,
multithreaded fork or a complete glibc/SDK release. The glibc public C header is
compile/layout checked here; no rebuilt glibc runtime guest is claimed. Final
F01–F09 integration needs its own exact source-bound combined tests.

Reproduction uses new output directories:

```sh
python3 tests/foundation_vma_capacity_host.py --output build/f07_capacity_host_qualified
python3 scripts/build.py --output-dir build/f07_system_qualified --vma-anonymous-capacity 512 --vma-other-capacity 1024
python3 tests/foundation_vma_capacity_guest.py --system build/f07_system_qualified --output build/f07_capacity_guest_qualified
```

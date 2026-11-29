# Combined foundation VM regression

**Passed: 27 checks across four actual guest runs.** The frozen combined source
is `259b4b962ba48e509e72332fe1e74bb4520ec1c8`, tree
`7aeac27eea1f14ec0282ab287db79fcc2d4910b5`. The independently built default VM
probe system is `e659f8d729c504e5`.

## Configuration and results

This run uses FD 256, anonymous VMA 256 and other VMA 512, with `vm1_probe=true`
and the existing COW fork path enabled. It does not use the separate expanded
FD/VMA build. QEMU 11.1.3 ran `pc-i440fx-10.0`, TCG, one `qemu64,+rdrand` CPU,
512 MiB RAM, an ISO boot and a private 512 MiB ATA work disk. Network was disabled.

| Suite | Passed | Observed behavior |
|---|---:|---|
| VM2 pages | 9 | Sparse 4 TiB reservation and backing, rollback and operation limits, six real page-protection faults, cancellation during staging and publishing, exact recovery. |
| VM2 foundation | 10 | Cross-page output and wait-word pins, timeout/wake races, pinned-process cancellation, peer freezing, concurrent VM transactions, bounded continuation, rollback, cancellation propagation and idle progress. |
| VM3 lifecycle | 3 | Two fork allocation-failure/hidden-page/isolation/exec rounds, followed by cancellation of a large fork and exact recovery. |
| VM3 native libc | 5 | Two xsh runs of the matching native/newlib mmap/fork subset, plus real NONE-read, read-only-write and RW-execute faults. |

All four starting resource observations were `(free=129455, tasks=4,
completions=1)`. All corresponding restoration checks passed. The foundation
runner intentionally removes one additional demo process before its final idle
case; both observations for that case were `(129477, 3, 1)`. Every serial resource
observation is retained in `report.json`, alongside the original per-suite
checks. Page faults in the fault cases are expected test outcomes.

The four unmodified runners compiled their own probes against this system's
matching native SDK. The system inventory contains 258 SDK artifacts. Before
and after the complete sequence, all 2,524 source entries and 328 system/SDK
artifact entries matched the original build manifest. The original build-time
`guest_qualification: not_run` values in `system_binding.json` remain unchanged;
the separate execution and suite reports record the later guest runs.

## Reproduction

Use the pinned XOS toolchain in a checkout of the source above. These commands
rebuild the isolated default probe system and run the same four entry points:

```sh
python3 scripts/build.py --output-dir build/final_system_vmprobe --vm1-probe
export XOS_QMP_TRANSPORT=pipe
python3 -u tests/vm2_pages_acceptance.py --system build/final_system_vmprobe --output build/final_vm2_pages
python3 -u tests/vm2_foundation_acceptance.py --system build/final_system_vmprobe --output build/final_vm2_foundation
python3 -u tests/vm3_lifecycle_acceptance.py --system build/final_system_vmprobe --output build/final_vm3_lifecycle
python3 -u tests/vm3_libc_acceptance.py --system build/final_system_vmprobe --output build/final_vm3_libc
```

The recorded compiler is GCC/G++ 16.2.0 with GNU Binutils 2.47.20260726.
`execution.json` preserves the actual relative runner arguments, times, exit
codes and tool versions.

## Evidence and derivation

All twelve serial, QEMU and runner log files are copied byte-for-byte, including
original serial line endings and prompt spaces. The four `*_report.json` files
are explicit portable derivatives: only QEMU executable, checkout, temporary
work-disk and QMP paths are replaced with named `${XOS_*}` parameters. Status,
checks, resource counts, flags and artifact digests are unchanged. Rules are in
`derivation.json`; the one root manifest binds both published bytes and the
original report digests. `execution.json` is an unchanged execution receipt.

The original private path-bearing reports and system/native-SDK build manifests
remain in the identified build outputs. Their digests are recorded in the root
manifest. Rebuildable ISO, ELF and object files are external artifacts and are
not claimed as files in this public package. This is a new qualification; no
older frozen report was modified or rebound.

## Limits

The separate VM2 4,096-position allocation sweep and accelerated `icount` mode
were not run. The VM3 lifecycle fixture did perform its own bounded fork-OOM
sweep in both recorded lifecycle rounds. Optional dash, a separate threading
SDK, GNU libc, Qt, the dedicated COW2 parent-exit-before-child-write case, SMP,
physical hardware and long-term stress are not covered by this package. These
27 passing checks do not alone claim the complete V1–V7 VM qualification or
change the SDK's `implemented_unqualified` status.

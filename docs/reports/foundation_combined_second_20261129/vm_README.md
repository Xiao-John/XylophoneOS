# H2 combined VM regression

**Passed: 27 checks across four actual guest runs.** Production source is
`2a620d80ec5d5b8241d4a6dc87b38f76a2f34234`, tree `dd988ab212d021bceb54fcb5bfde5003e8cb87fb`. The rebuilt default probe system is
`5410f427fa26a61d`. These runs use new `_v2` outputs; earlier reports
retain their original sources and outcomes.

## Configuration and results

The system uses FD 256, anonymous VMA 256 and other VMA 512, with
`vm1_probe=true` and the existing COW fork path enabled. The separate expanded
capacity build is not used by these four suites. QEMU 11.1.3 used TCG,
`pc-i440fx-10.0`, one `qemu64,+rdrand` CPU, 512 MiB RAM, ISO boot and a private
512 MiB ATA work disk, with networking disabled and QMP FIFO transport.

| Suite | Passed | Observed behavior |
| --- | ---: | --- |
| VM2 pages | 9 | Sparse 4 TiB reservation/backing, rollback and limits, six actual protection faults, staging/publishing cancellation and recovery. |
| VM2 foundation | 10 | Cross-page and wait-word pins, timeout/wake race, pinned-process cancellation, peer freezing, concurrent VM operations, bounded continuation, rollback, cancellation propagation and idle progress. |
| VM3 lifecycle | 3 | Two fork OOM/hidden-page/isolation/exec rounds, followed by large-fork cancellation and recovery. |
| VM3 native libc | 5 | Two xsh runs of the matching native/newlib mmap/fork subset, plus actual NONE-read, read-only-write and RW-execute faults. |

All four initial resource baselines were
`(129456, 4, 1)` (free pages, tasks,
completions), and all restoration assertions passed. `vm_report.json` retains
every observed serial resource sample. The foundation runner deliberately
removes another demo process before its last idle case; both observations
there were `(129478, 3, 1)`.
Protection faults in the designated fault cases are expected test outcomes.

Before and after all four suites, the exact complete 2524-source set and all
328 system/SDK artifacts matched the original build manifest. The system
inventory includes 258 matching native SDK artifacts. Each unmodified runner
compiled its actual guest probe against that SDK. Build-time qualification
fields remain unchanged; later execution results are separate evidence.

## Reproduction

```sh
python3 scripts/build.py --output-dir build/final_system_vmprobe_v2 --vm1-probe
export XOS_QMP_TRANSPORT=pipe
export TMPDIR=/tmp
python3 -u tests/vm2_pages_acceptance.py --system build/final_system_vmprobe_v2 --output build/final_vm2_pages_v2
python3 -u tests/vm2_foundation_acceptance.py --system build/final_system_vmprobe_v2 --output build/final_vm2_foundation_v2
python3 -u tests/vm3_lifecycle_acceptance.py --system build/final_system_vmprobe_v2 --output build/final_vm3_lifecycle_v2
python3 -u tests/vm3_libc_acceptance.py --system build/final_system_vmprobe_v2 --output build/final_vm3_libc_v2
```

Use fresh output directories and the pinned XOS toolchain. Actual relative
arguments, UTC times, return codes and tool versions are in
[vm_execution.json](vm_execution.json). The compiler was GCC/G++ 16.2.0 with
Binutils 2.47.20260726.

## Evidence and limits

All 12 serial/QEMU/runner logs and the execution receipt retain their original
bytes, including serial CRLF and prompt spaces. The four reports are explicitly
portable derivatives: only QEMU executable, checkout, work-disk and QMP paths
are parameterized. [vm_derivation.json](vm_derivation.json) records the rules;
[vm_original_bindings.json](vm_original_bindings.json) binds the external
original report, log, build-manifest and probe bytes. No other report fields
change. The final combined root manifest covers these public leaves.

The separate VM2 4096-position allocation sweep and `icount` mode were not run.
The lifecycle suite did execute its own bounded fork-OOM sweep twice. Optional
dash, separate threading SDK, GNU libc, Qt, dedicated COW2 parent-exit before
child-write, physical hardware, SMP and long-term stress are outside this
package. These 27 checks alone do not establish the complete V1-V7 VM gate or
change the SDK's existing qualification label.

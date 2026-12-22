# F24 · F11 execution-domain mainline reconciliation

Date: 2026-12-06

## Scope

Reconcile the F24 multicore runtime (#592, `edbde1b4`) with the existing
F11/F28/F29 mainline (`22041d48`). This preserves the new authenticated IPC peer
budget and grant-reference queries, execution-domain lifecycle/authorization,
and the PCM runner option while retaining CPU-local scheduler state, remote
exit deferral, and address-space retirement.

The original F11 SYSCALL entry stored user and kernel RSP in global slots.
The fixed four-CPU profile now has four assembly entry points, selected by each
CPU's LSTAR. Every entry references only its own RIP-relative RSP slots;
`set_kernel_stack` updates that CPU's TSS and SYSCALL slot together. The entry
does not trust user FS/GS or overwrite additional user registers. The original
IRET frame, selectors, FMASK, return validation, and native-entry denial remain.
The closing-process dispatch guard also routes vector 129 through the existing
reschedule/exit path before creating another execution-domain trap or wait.

F11 traps now arm the common wait generation. Completion publishes through
`ready_with` so the target's owner CPU sets RAX and readiness; inbox pressure
retains the same generation's terminal result. Expiry and release remain under
the shared kernel gate and respect remote process finalization.

The existing trace switch exposes at most one F11 trap per CPU and one resume
per directed remote CPU pair. The guest runner adds `--cpus` and a bounded
`--integration` profile: write/unknown-call returns, cross-page copy, native
bypass, bad stack, timeout, broker/controller exits, and unbound SYSCALL denial.
It omits the 100-cycle stress and capacity/copy-quota matrices and requires
observed entries on at least two CPUs plus an owner-CPU remote resume.

## Targeted checks before final mainline merge

- PASS: existing F11 binding-table host test (`binding=104 table=1680`).
- PASS: existing production scheduler core/inbox host test, including owner
  rejection, stale wait identity, bounded overflow, and 2,000 concurrent records.
- PASS: production interrupt assembly, including the four LSTAR entries,
  with the pinned SDK NASM flags and warnings treated as errors.
- PASS: production `exceptions.cpp` with the pinned cross compiler and normal
  repository kernel flags.
- PASS: default production `tasks.cpp` object with the pinned cross compiler.
  As in `kernel_runtime_compile.py`, generated-image inputs were extern
  declarations only. This check does not link an image or qualify a guest.

Outputs are external under `f24-reconcile-checks`; source and build data remain
separate. These first-stage checks preceded the final integration and guest
below; they do not substitute for that guest.

## Ordered mainline integration

The final integration includes main `78a204af` after #591, preserving all prior
F25/F26/F27 merges. The NVMe/Virtio bootstrap keeps the authenticated CPU-local
caller. The idle scheduler keeps the permanent CPU stack/CR3 retirement before
remote reclamation, then drains owner wakes and execution-domain expiry. The
address-space retirement guard still precedes `domain_release` and resource
destruction. No #604 composition files or guest evidence were imported.

## Final build and bounded guest

PASS on the first run: the default production build, followed by one
`--integration --cpus 4` F11 guest. Commands inside the pinned SDK, shown from
the source checkout with external output directories:

```sh
python3 scripts/build.py --output-dir ../f24-reconcile-build
XOS_QMP_TRANSPORT=pipe python3 tests/mwh_execution_domain_guest.py \
  --system ../f24-reconcile-build --output ../f24-reconcile-guest \
  --integration --cpus 4
```

The build used GCC/G++ 16.2.0, Binutils 2.47.20260726 and NASM 3.02; the guest
used QEMU 11.1.3. The default Files capacity was 256 FDs/handles, 1024 global
descriptions and 256 objects, with the ATA backend. No new capacity or storage
profile is qualified by this run.

| Bound input or artifact | Identity |
| --- | --- |
| Tested production source commit | `9993976a49c6c2fa52e433958023abed08a5fc62` |
| Source SHA-256 / build ID prefix | `2e8d40e3dfce211a9cf4a985627f60003faac64f7e8c74722ff128cf8b65adcc` |
| System manifest SHA-256 | `66a3c433d9a78322b79dce844ad5ff6312d10d4bc1a2894e92d9c86a07fb3b3d` |
| ISO SHA-256 | `5e46b7cb5204aa516c6440e91752a838535b64dae051451c409845327e45f66d` |
| Native SDK manifest SHA-256 | `d88d0e0df68e77d1c9813f9cb424932506609e128d422b9f7787322b09ae8031` |

The runner verifies the source, system, native SDK inventory and fixture
hashes before and after execution. Only this contract and work log changed
after the tested production commit.

The guest reported all four CPUs online. It observed SYSCALL entry on CPUs 0
and 3, plus owner wakes from CPU 2 to CPU 3 and CPU 0 at wait generation 1.
This establishes the observed BSP/AP entry and remote completion paths;
it does not claim all four LSTAR entries were exercised simultaneously.

All seven integration commands passed: write/unknown-call returns, cross-page
copy, native bypass refusal, bad-stack refusal, timeout, broker exit and
controller exit. The separate unbound SYSCALL probe was killed as expected.
Every case returned to the same resource baseline: 129398 free pages, 3 tasks
and 1 completion. No production correction or guest retry was needed.

Evidence remains in external `f24-reconcile-guest/report.json` and `serial.txt`,
with build identity in `f24-reconcile-build/manifest.json`. Allocated output
sizes were 68 MiB for the build, 776 KiB for the guest and 3.5 MiB for earlier
targeted checks. The ten explicitly selected reconciliation files passed the
public-evidence path scan with no findings.

NOT RUN: the 100-cycle stress, binding-capacity/copy-quota matrix, dynamic
loader, WeChat, signals, clone/exec and shared-COW/pager combinations. This
bounded run does not renew the full earlier single-CPU matrix on four CPUs.

## Evidence boundary

The earlier #604 composition and its guest predate `execution_domain.inc`.
They cannot establish the new F11 entry's CPU slot isolation, AP LSTAR setup,
or execution-domain wait/wake generation behavior. The new source-bound guest
above supplies the limited integration evidence. This work does not qualify dynamic Linux
loading, multi-thread execution domains, signals, clone/exec, or the full
shared-COW/pager combinations.

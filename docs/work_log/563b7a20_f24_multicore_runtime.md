# F24: real multicore runtime and page-invalidation rendezvous

Date: 2026-12-06. Author: Codex. Branch: `codex/f24-multicore-runtime`.
Base: `1d8ccb99080e45de46aacd2a8fdb57509fd0b8a9` (boot topology PR #585).

## Scope and behavior

This slice consumes the normalized MADT input in a real xAPIC INIT/SIPI AP
startup path, then runs different user processes on up to four CPUs. It is not
an isolated host scheduler model. The existing single-CPU path is retained.
The first implementation serializes kernel shared-state mutation and places
all threads of one process on one CPU; an idle CPU can migrate a whole inactive
process group. It does not claim parallel execution of a process's threads,
parallel kernel service paths, hotplug, x2APIC or mixed-load qualification.

The low-memory AP trampoline transitions through protected and long mode using
immutable per-AP records and distinct stacks. Each CPU loads its own GDT, TSS,
IO bitmap and exception stacks. Current CPU identity is taken from CPUID's
hardware APIC ID rather than a user-controlled FS/GS value. AP startup has
bounded delivery/readiness waits and parks late or rejected APs before user
execution. A missing ACK at runtime never becomes an invented offlining proof.

Scheduler current state, scan cursor, accounting and idle state are per CPU.
The shared kernel entry gate serializes the existing allocator, process/thread
tables, IPC predicates, VM continuations and charges. No blocking IPC/device or
interrupt wait retains it. The gate's lock order and remaining bounded-entry
limitation are recorded in `contracts/smp_foundation.md`. An idle scheduler
switches to a permanent CPU stack before clearing references to the previous
thread, so another CPU cannot reclaim the stack still executing idle code.
`enter_frame` preserves restored RAX and the selected FS base, including when
an idle CPU resumes an existing thread.

Remote wakes use reschedule IPIs, validated wait generations and bounded inboxes.
A per-thread pending terminal result survives inbox pressure and moves with an
inactive process group; the destination drains both the inbox and retained
pending slots. Remote exit first prevents new admission, then asks the executing
CPU to finalize; stack/root release waits until no CPU still owns the process.
Only the BSP PIT advances global time. AP local timers are calibrated for
preemption and never advance the global clock.

Per-page unmap, protection reduction, COW PTE publication and empty page-table
unlink now join the real address-space generation/ACK lifecycle. The target
mailbox has a non-wrapping sequence bound to root/identity/generation and does
not take the kernel entry gate. A CPU waiting for that gate still polls and
flushes the mailbox; the interrupt handler also reloads CR3 before ACK. Data or
table backing is released only after every target ACK. Timeout restores the
old PTE and retains output parameters, physical pages, table links and charges.
The existing resource error propagates out of the paging layer. This is a
full-context shootdown implementation of range invalidation, with no PCIDs or
global user mappings.

## Modified areas

- `arch/x86_64/smp.*`, `ap_trampoline.asm`, exception/interrupt entry and CPU-time
  files: topology admission, actual AP execution, APIC timer/IPIs, CPU stacks,
  entry serialization and lock-independent TLB service.
- `arch/x86_64/tasks.cpp`: core-local accessors, process placement/migration,
  retained wake delivery, deferred remote exit and safe idle-stack transitions.
  The large mechanical accessor replacement is necessary to remove the old
  singleton current process/thread/accounting state. The device/display/budget
  include files only receive corresponding accessor substitutions.
- `arch/x86_64/paging.cpp`, `core/tlb_rendezvous.hpp`, `core/tlb_mailbox.hpp`:
  per-CPU CR3 residency, per-page invalidation tickets and safe reclamation.
- `core/clock.cpp`, `kernel_main.cpp`, `platform.hpp`: atomic BSP clock
  publication and topology initialization before per-CPU exception setup.
- `scripts/build.py`, `scripts/run_qemu.py`, `tests/boot_smoke.py`: link the
  startup trampoline and accept explicit 1/2/4 CPU guest profiles, preserving
  the one-CPU default.
- `tests/tlb_rendezvous_host_test.cpp`, `tests/smp_runtime_guest.py`: targeted
  production mailbox/paging checks and a reusable small guest probe.

No public syscall, SDK structure or error-number assignment changes.

## Build and evidence

The fixed pre-release SDK supplied the repository-locked tools:
`x86_64-elf-g++ 16.2.0`, binutils `2.47.20260726`, NASM `3.02`, and
QEMU `11.1.3`. The SDK toolchain audit passed before building. Scoped build
output is `build/f24_runtime`; generated outputs total approximately 52 MiB
before the small test disks/logs. No shared build directory was overwritten.

Commands, with the source and host-output directories supplied by the caller:

```sh
xos-sdk --workdir "$XOS_SOURCE" /bin/bash -c \
  'python3 scripts/build.py --output-dir build/f24_runtime'
python3 tests/tlb_rendezvous_host.py --output "$XOS_F24_HOST_OUTPUT" --sanitize
```

The full system linked successfully: kernel 1,091,536 bytes; build ID
`45e3beeeb1806255`; ISO SHA-256
`5c200c038e2b99d16d6489e1e52fef066c3b15f4e91ced232213d0985f080d03`.
An initial link exposed GCC's lowering of builtin population count to an
unlinked libgcc helper. Counting the four supported mask bits directly fixed
that freestanding dependency; the subsequent full build passed.

The real guest flow was first run as the short generated
`build/f24_runtime/probe_smp.py` driver for CPU counts 2, 4 and 1. The same
flow is now maintained in `tests/smp_runtime_guest.py`, with artifact binding
and structured result output added. Reproduction commands are:

```sh
XOS_QMP_TRANSPORT=pipe python3 tests/smp_runtime_guest.py \
  --system build/f24_runtime --cpus 2
XOS_QMP_TRANSPORT=pipe python3 tests/smp_runtime_guest.py \
  --system build/f24_runtime --cpus 4
XOS_QMP_TRANSPORT=pipe python3 tests/smp_runtime_guest.py \
  --system build/f24_runtime --cpus 1
```

All actual runs used QEMU TCG, the existing PC machine profile, 512 MiB RAM,
`qemu64,+rdrand`, the built ISO and a fresh 16 MiB FAT work disk. The first QMP
attempt failed because the execution environment disallows Unix sockets; the
repository's existing pipe transport then worked. No kernel workaround was
needed. The packaged runner's additional report-writing wrapper was syntax
checked, not rerun as an additional qualification pass.

| profile | observed result | baseline `(free, tasks, completions)` |
|---|---|---|
| 1 CPU | Xshell, child exit, sleep, read-only fault, exact recovery passed | `(129381, 5, 1)` |
| 2 CPUs | AP ready/user entry, same process checks and recovery passed | `(129380, 5, 1)` |
| 4 CPUs | all three APs ready/user entry, same checks and recovery passed | `(129380, 5, 1)` |

The extra retained page on multi-CPU profiles is the LAPIC mapping's page
table. The normal demo child returned 42, the sleeping child returned -7,
and the read-only probe faulted with vector 14. After each, Xshell remained
responsive and resource counters returned exactly to that profile's baseline.
The initial sender/receiver tasks also exchanged messages on different owner
CPUs before the probe stopped them.

Serial logs are in `build/f24_runtime/`; their hashes preserve the result if
rebuildable artifacts are subsequently cleaned:

| log | SHA-256 |
|---|---|
| `smp_1_serial.log` | `825b6c80d38d181b239e61ee462616ed30bdade20d27fe4b896018b63cdb01e8` |
| `smp_2_serial.log` | `6cce583649f0c7e5b6c1a658605c197a0d013f9d7ad85a481927d9e6755cb220` |
| `smp_4_serial.log` | `ad9306c18590fa60d65f7aa71dd08dc5b45acdac0df7e2c448307d4cba59defc` |

The host check compiled production paging and allocator code with only ISA
boundaries replaced, plus the production mailbox. Its six groups passed under
UBSan: CR3 retirement, per-page timeout preserving PTE/output/backing/tables,
late flush reconciliation, root reuse/offlining identity, bounded registry
admission and exactly-once reclamation, and failed/superseded mailbox flushes.
The latter explicitly replaces a request during its flush and verifies that
the old ACK cannot complete a new identity on the reused root.

## Remaining work and next slice

Some existing IPC grant revoke, VM continuation and COW copyout callers assume
page removal/publication cannot fail and still halt on the newly fallible
result. The paging layer retains backing safely, but those callers do not yet
provide the full typed quarantine/reconciliation behavior required by F24.
Continue with an independent lifecycle slice, preserving partially removed
mapping references and exact charges on retry. F27 separately owns the device
DMA/MMIO teardown adaptation; do not duplicate that implementation.

The global entry gate assumes its owner keeps executing; recovery from a CPU
that dies while holding it is not implemented. Explicit migration stress,
remote CPU nonresponse injection, IRQ overflow, full thread/TLS/FPU suites,
network/display/build mixed load and tail-latency qualification were not run.
The broad Gate B/C/D qualification remains open. These narrow checks establish
real AP execution and initial process isolation/recovery, not completion of
all F24/D6 acceptance gates.

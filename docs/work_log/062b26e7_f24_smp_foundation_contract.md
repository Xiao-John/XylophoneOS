# 062b26e7 · F24 x86-64 SMP foundation contract

## Scope

This is the first F24 module from `docs/plans/foundation_expansion.md`. It
delivers the interface and concurrency-dependency contract before any SMP
implementation. The source baseline is `main@e98110f7997ab33a1f028216027f4be25462bf00`,
which is still the single-CPU x86-64 profile.

The module adds:

- a generic ownership and lifecycle model for core-local and shared state;
- acquire/release publication rules, lock ordering and the no-sleep-under-spin
  invariant;
- cross-CPU wake sequencing with generation checks and explicit IPI boundary;
- scheduler migration and exit/revoke rules;
- address-space generation and TLB shootdown acknowledgement semantics;
- separation of local timer programming, interrupt completion and C29
  monotonic deadlines;
- bounded completion/backpressure and F20 observation fields; and
- staged host-model, 2-vCPU and 4-vCPU acceptance gates.

The x86 adapter owns APIC/IPI delivery and local invalidation. The generic core
owns lifetimes and failure semantics. C28's user-space driver boundary is
unchanged.

## Deliberate boundaries

This is a documentation-only PR:

- no kernel, SDK, test, build or generated source changed;
- no syscall number, wire field or public capability was allocated;
- no affinity, migration or CPU-count user ABI is implied;
- CPU hotplug, NUMA, real-time scheduling, a second ISA and physical hardware
  qualification remain separate work;
- single-CPU compatibility remains the baseline; F24, D6 and all guest gates
  remain not implemented/not run.

A TLB shootdown timeout leaves mappings and backing objects quarantined; it
cannot be reported as successful unmap or permit page reuse. Unknown results
remain observable and are not automatically replayed.

## Validation

The branch was created from current `main` and the contract was read back after
each write. The following checks were performed against the committed content:

1. headings and section numbering are unique after adding the dependency section;
2. every relative link introduced by the contract/work log resolves to an
   existing path in the main tree;
3. the contract contains explicit `contract-only`, `implementation not started`,
   `NOT_RUN` and `no syscall` boundaries;
4. the plan and work-log index changes are documentation-only; and
5. the source baseline and the existing single-CPU qualification are named
   without changing their historical evidence.

Host scheduler modeling, QEMU 2-vCPU/4-vCPU runs, SMP kernel builds and
performance/tail-latency measurements are **NOT_RUN** by design and are the
next implementation modules.

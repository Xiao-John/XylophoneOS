# F24 x86-64 SMP foundation contract

Status: **real xAPIC AP startup and per-CPU execution implemented; narrow
1/2/4-vCPU startup/process-lifetime probes passed** (2026-12-06).

The first runtime uses up to four CPUs, process-group placement and a serialized
kernel entry gate. Different processes execute concurrently in user mode; a
process's threads execute on one CPU at a time. It adds no syscall or public
SDK ABI. Grant failure recovery and owner-local VM/copyout publication are now
connected to the real paging lifecycle. Full mixed-load qualification and
bounded kernel-entry failure isolation remain open; the narrow probes do not
close F24. Device teardown is tracked separately by F27.

The contract follows C20 (justify new mechanisms), C24 (separate generic
mechanisms from ISA and platform details), C25 (make failure and stale
references observable), C29 (keep time domains explicit), and C31 (build a
reusable foundation instead of presenting a shortcut as completion).

## Why the single-CPU baseline is insufficient

The existing single-CPU path serializes scheduler ownership, page-table
mutation and completion delivery by construction. That makes it a useful
compatibility control, but it cannot expose the races F24 is intended to
remove: a waiter can be woken by a different CPU, a stale translation can
survive after the mutator returns, and an exiting owner can race with a
remote completion. Increasing a table limit or adding another service thread
would not establish those lifetimes. F24 therefore introduces the smallest
shared ownership and acknowledgement rules needed for the planned 2-CPU and
4-CPU profiles; it does not claim that the current single-CPU implementation
is defective within its existing scope.

## 1. Scope and non-goals

F24 covers the foundations needed for:

- two-CPU correctness and four-CPU mixed-load qualification;
- cross-CPU wakeups and scheduler ownership transfer;
- address-space and page-table invalidation, including TLB shootdown;
- process/thread exit while another CPU is running the object;
- IPC, timer and interrupt completion without lost wakeups; and
- bounded observation of concurrency pressure and recovery.

The first implementation profile is x86-64 with a fixed online CPU set known at
boot. CPU hotplug, NUMA placement, SMT policy, migration across physical
machines, real-time scheduling, and a second ISA are outside this contract.
They require separate contracts and acceptance evidence. F24 also does not
turn a device data path into kernel code: C28 still requires user-space
drivers, while the kernel supplies only the interrupt, authorization, DMA and
lifecycle mechanisms that have already been justified.

No user-facing affinity, priority, CPU-count, or scheduler syscall is
introduced by this document. A future public control or observation field must
be registered in `docs/contracts/abi_registry.md` before implementation and
must retain old-client behavior.

## 2. Profile and terminology

A **CPU** is an online logical processor in the fixed boot profile. A **core
owner** is the CPU that may mutate a core-local run queue without taking a
global scheduler lock. A **thread owner** is the CPU currently responsible for
running or transitioning a thread. Ownership is a runtime fact, not a
permission granted by a thread name or self-reported field.

A **shared object** has a lifecycle state and a stable generation. Relevant
objects include threads, processes, address spaces, VMAs, IPC endpoints,
notifications, wait sets, grants, pipes, Files sessions and device
authorizations. A pointer, handle or token is valid only while its generation
is live and its owner has not revoked it.

The initial target profiles are:

| profile | purpose | required evidence |
|---|---|---|
| 1 CPU | compatibility control | existing single-CPU suites remain green |
| 2 CPU | correctness gate | cross-CPU wake, unmap/revoke, exit, timeout and IRQ completion |
| 4 CPU | pressure gate | mixed consumers, repeated migration, resource recovery and tail latency |

A 2-CPU or 4-CPU run is not a substitute for the other profile. The system
image, SDK, QEMU configuration and input sources are frozen separately for
each qualification.

## 3. Ownership model

### 3.1 Core-local state

Each online CPU owns its current-thread pointer, idle state, local run queue,
local scheduler sequence, local interrupt nesting and local timer programming.
A CPU may update this state without publishing a partially initialized value to
another CPU.

A thread may be present in at most one runnable queue. Moving a thread between
queues is a transaction:

1. mark the thread as migrating or otherwise non-runnable;
2. remove it from the source queue;
3. publish the destination owner and generation;
4. enqueue it exactly once on the destination queue; and
5. publish runnable state and send a wake IPI if the destination may sleep.

A failed migration leaves the thread owned by the source CPU or in a terminal
state. It must not appear runnable on both queues, and it must not be counted
as runnable while detached from both queues.

### 3.2 Shared state

Shared objects use an explicit lifecycle state and a lock or atomic ownership
rule. The implementation must document the rule at the type boundary; a
directory name or a current CPU number is not sufficient evidence.

The minimum states are:

`live -> closing -> closed` and, where an operation may be uncertain,
`live -> revoking -> revoked`. A generation increments before an old
reference can be reused. Any CPU that observes `closing` or `revoking`
must stop admitting new work and return the contract's real failure or unknown
result to its caller.

An object can be freed only after:

- no CPU can acquire a new reference;
- all in-flight operations have either completed or reached their documented
  unknown-result boundary;
- all queued wakeups, completion records and deferred releases have drained;
- any page-table, DMA or interrupt acknowledgement required by the object is
  complete; and
- the generation is retired so a stale reference cannot name a later object.

This rule applies equally to normal exit and service failure. A surviving
client may observe a bounded error; it must not be told that an operation did
not execute merely because the owner died.

### 3.3 Lock ordering and blocking

The implementation must publish one lock-order table before introducing the
second CPU. The required invariant is:

- local run-queue locks precede no shared service lock;
- an address-space/VMA lock precedes page-table mutation for that address
  space, but a page-table lock is never held while waiting for IPC or a device;
- IPC endpoint and wait-set locks are acquired in endpoint identity order;
- resource-accounting locks are acquired after object identity locks; and
- no spin lock, interrupt-disabled section or TLB-shootdown rendezvous waits
  on a blocking IPC, filesystem operation, timer deadline or user thread.

If a lock cannot be acquired within the bounded operation deadline, the caller
receives the existing timeout or resource error. The implementation must not
silently retry a side effect after the deadline.

State transitions that are observed by another CPU use release publication and
acquire observation (or an explicitly stronger ordering where the architecture
requires it). Initialization of a shared object happens-before its generation
is published. A CPU must not infer ownership from a relaxed read of a state
flag, and a wake sequence must be read with the same ordering used to publish
it. The implementation should keep the ordering primitive in the generic
core; x86-64's stronger default ordering must not become an accidental ABI.

## 4. Cross-CPU wakeup and wait protocol

A wait predicate is evaluated under the object's ownership rule. The waiter
publishes its wait state before testing the predicate for the final time. The
waker changes the predicate and then publishes a wake sequence. The sequence
number, rather than an unprotected boolean, closes the lost-wakeup window.

The required order is:

1. waiter records the object generation, deadline and wake sequence;
2. waiter publishes `waiting`;
3. waiter rechecks the predicate and sequence;
4. if the predicate is false, waiter arms the local wait record and may sleep;
5. waker changes the predicate, increments the sequence and queues one wake;
6. the destination CPU observes the new sequence and removes the wait record; and
7. waiter returns success, timeout, cancellation, closed, revoked or unknown
   according to the observed state.

A wake is a hint, not proof that the predicate is true. Spurious wakeups are
allowed; returning "not ready" from a stale negative snapshot is not. A closed
endpoint, revoked grant or exited owner wakes waiters with the corresponding
typed result. An already-ready object must complete without waiting for a
remote CPU.

Cross-CPU wake delivery uses an internal IPI or equivalent platform mechanism.
The IPI path carries only an identity and generation; it does not carry a
service policy or a user payload. Coalescing multiple wake hints is allowed
when the sequence number remains monotonic. Dropping the final wake is not
allowed.

The existing monotonic deadline is the only deadline used for this protocol.
A CPU-local timer count, interrupt timestamp or device counter must be
converted explicitly before comparison. Interrupt delivery and acknowledgement
must not advance or recalibrate system time.

## 5. Scheduler and migration boundary

The scheduler may use per-CPU queues and work stealing, but the first profile
must keep the transition rules observable and deterministic enough to debug.
Each context switch records:

- source CPU and destination CPU;
- thread generation and state before/after;
- the scheduler sequence that authorized the transition; and
- whether the transition was local, a wake IPI, or an explicit migration.

A runnable thread that is not selected remains runnable and owned by exactly one
CPU. A sleeping or blocked thread has no runnable-queue ownership. A thread
that exits while another CPU is preparing it for execution moves through
`closing`; the destination CPU must reject the stale generation and release
its temporary reference.

The first implementation does not promise fairness, real-time latency or a
stable CPU assignment. It must preserve existing single-CPU scheduling and
thread lifecycle semantics. Any change to priority, preemption points or
quantum units requires a separate performance and time-domain record.

## 6. Address-space and TLB shootdown

A page-table or VMA operation publishes an address-space generation before
invalidating a mapping. Each CPU caches the last observed generation for that
address space. A shootdown request contains:

- address-space identity and generation;
- page range or full-address-space scope;
- operation (invalidate or permission reduction); and
- the set of target CPUs that may have run the address space.

The initiator must not free a page, grant, VMA, or backing object until every
target CPU has acknowledged the requested generation or has been taken out of
the online set by an independently recorded platform transition. An
acknowledgement means that the target has invalidated its local translation
and dropped any temporary reference; it does not mean that a user operation
succeeded.

If the rendezvous deadline expires, the mapping operation returns the existing
timeout or resource failure and leaves the backing object quarantined. It does
not report successful unmap, reuse the physical page, or replay a write. The
next operation may reconcile the recorded generation and complete cleanup.
A failed shootdown must preserve unrelated address spaces and descriptors.

The x86 instruction used for local invalidation belongs in the `arch/x86_64`
adapter. The ownership, generation, acknowledgement and failure semantics are
generic and must remain testable without depending on a particular instruction.

## 7. Timers, interrupts and completion

Timer programming is per CPU; timer meaning is global and comes from the
existing monotonic time contract. The implementation must distinguish:

- a timer interrupt being delivered;
- a deadline becoming eligible;
- a wait predicate becoming true; and
- an interrupt or device completion being acknowledged.

An interrupt handler may enqueue a completion and wake a waiter, but it may not
run a service policy, mutate a user-space protocol, or silently adjust the
system clock. Device data paths remain user-space responsibilities under C28.

A completion queue has bounded capacity and an explicit overflow result.
When capacity is exhausted, the producer reports backpressure or quarantine
according to the owning contract; it does not overwrite an older completion or
claim that the consumer observed it. Closing a device or endpoint wakes
consumers and retires the completion generation.

## 8. Process exit, revoke and resource accounting

Exit and revoke are multi-CPU transactions. The owner first publishes the
closing generation, prevents new admission, and records the operation's
deadline. Other CPUs may finish already admitted work, but they must release
their references before the final close. The finalizer then:

1. marks the object closed or revoked;
2. drains waiters and completion records with typed results;
3. waits for required TLB, IRQ and DMA acknowledgements;
4. returns task, IPC, pipe, Files, socket and page charges exactly once; and
5. retires the generation before reusing any slot.

A child or unrelated owner must keep progressing when a different process tree
hits its quota. Per-tree budgets and global capacities remain separate, and a
migration or wake IPI must not multiply a delegated budget. Observation of a
partially completed finalization reports the actual state and an explicit
unknown field where the operation cannot yet be determined.

## 9. Dependencies and layering

F24 consumes the contracts already delivered or explicitly staged by the
foundation route:

- F21 supplies physical-page ownership, pressure attribution and release; a
  shootdown cannot return a page to that allocator before its acknowledgements.
- F22 supplies VMA generations, COW/page-provider lifetimes and file pin
  semantics; map, fault, protect and unmap operations use the same object
  generation rather than inventing a second mapping identity.
- F23 supplies task, FD, pipe, Files, IPC and socket capacity profiles; a
  cross-CPU wake or migration may move ownership but cannot mint capacity or
  bypass an existing admission limit.
- Existing process exit, wait, endpoint, timer and device-authority contracts
  supply typed errors and deadlines. F24 composes them; it does not replace
  their service policy or add a driver path.

The generic core owns state transitions, references, lock ordering and
acknowledgement records. The x86-64 adapter owns APIC/IPI delivery and local
TLB invalidation. The platform timer adapter owns programming a local timer.
Both adapters report delivery or acknowledgement failure to the generic core;
neither adapter decides whether a Files, network or display operation is
allowed.

## 10. Observation and diagnostics

F20 observation is extended conceptually, without changing its public ABI in
this contract. An SMP-aware report should expose, for each sample:

- online CPU set and the sample's CPU identity;
- runnable, running, waiting and migrating counts;
- pending wake hints and shootdown generations;
- completed, timed-out, revoked and backpressured operations;
- per-owner resource usage and the first observed exhaustion; and
- fields that were not sampled.

Samples are point observations, not a global instantaneous snapshot. A report
must bind the kernel image, SDK, configuration, QEMU/host, input source and
logical-time profile. A host-only scheduler model cannot be presented as guest
qualification.

## 11. Acceptance gates

The implementation is complete only when each gate has its own source and
artifact binding:

### Gate A: host state model

A deterministic two-CPU model exercises queue ownership, wake sequence
coalescing, stale generations, deadline expiry and finalization. Ordinary and
sanitized runs must cover both success and each typed failure. The model is a
design aid; it does not qualify the kernel.

### Gate B: two-CPU guest

A fresh 2-vCPU guest runs independent probes for:

- cross-CPU wake and wait-set close;
- map/protect/unmap with TLB shootdown and stale-reference rejection;
- process and thread exit during migration;
- finite timer/IPC deadlines and late completion handling; and
- authorized interrupt completion with bounded overflow/backpressure.

Each probe checks unrelated-process progress and exact resource recovery.

### Gate C: four-CPU mixed load

A fresh 4-vCPU guest runs multiple files, IPC, pipe, network and display
consumers while a bounded build task runs. It records queue ownership changes,
shootdown acknowledgements, first exhaustion, recovery and interaction tail
latency. One profile's pass cannot be reused for another profile.

### Gate D: regression and evidence

The existing 1-vCPU suites remain green. The report keeps earlier failures and
not-run entries, uses a flat manifest for new evidence, and states all
unsupported features. No release or “SMP complete” claim is made from a
contract-only PR.

## 12. Current implementation

### Platform and per-CPU execution

The BIOS ISO-file/disk loader supplies boot_info v3 normalized CPU topology.
Raw ACPI reads, checksums and MADT validation remain in the loader. Hardware
IDs are unique and bounded at four; unsupported x2APIC/overcapacity is rejected
rather than truncated. v1/v2 input retains the single-CPU path. The DMA-remapping
record is separate and consumed by F27. See the
[boot receipt](../work_log/f8770223_f24_bios_platform_topology.md).

`arch/x86_64/smp.cpp` consumes that topology and starts APs with xAPIC INIT/SIPI.
The low-memory trampoline has immutable per-AP startup records and a distinct
permanent stack for every CPU. Each CPU has its own GDT, TSS/IO bitmap, exception
stacks, current process/thread, ready-table cursor and CPU accounting. CPU
identity comes from the hardware APIC ID, not a user-controlled GS value.
Late/failed startup is rejected before user execution; a runtime timeout is
never treated as an offlining proof. Hotplug and x2APIC remain unsupported.

The BSP PIT is still the sole writer of global monotonic time. APs calibrate
and program their own local APIC quantum timer; receiving that interrupt does
not advance the global clock. Reschedule and TLB IPIs use distinct vectors.
The kernel drops its entry gate before `sti; hlt` waits and reacquires it on
resumption. Scheduler idle execution moves to the permanent CPU stack before
releasing the previous process/thread references, so remote reclamation cannot
free an idle CPU's active stack.

### Shared ownership and lock order

The first runtime serializes kernel mutations with one acquire/release entry
gate. The existing allocator, object tables, endpoint predicates, VMA records,
continuations and resource accounting are owned by that gate. This establishes
one explicit shared-state ownership rule while allowing concurrent user
processes; it is not a claim of parallel kernel execution or fine-grained
service locks.

| acquisition order | ownership rule |
|---|---|
| kernel entry gate | outermost runtime owner of shared kernel mutation |
| scheduler inbox / address-space registry | bounded try-lock, always released before callbacks or waits |
| TLB mailbox publication | single initiator under the gate; sequence/fields published atomically |
| TLB mailbox consumption | target CPU only; takes no gate or registry lock |

There is no blocking IPC, device wait or timer sleep while retaining the gate.
TLB rendezvous has a finite execution-counter deadline and targets can flush
while spinning to acquire the gate, preventing gate/shootdown inversion. The
entry gate itself still assumes a progressing kernel CPU; recovery from a CPU
that dies while owning it is not implemented and is not covered by the narrow
qualification. This remains a limitation against the full bounded-admission
contract in section 3.3.

`core/scheduler_core.hpp` provides core-local state and non-wrapping scheduler
sequence. The ready set remains the existing bounded object-table scan. All
threads in one process share an owner CPU. An idle CPU may move a whole inactive
process group under the gate; running groups and active VM continuations cannot
be stolen. This preserves the existing single-executor continuation and COW
publication assumptions without exposing a new affinity ABI.

Each blocking entry advances its wait generation. `ready_with` retains the
first terminal result in a per-thread pending slot, then attempts publication
to the destination's 32-record inbox and sends a reschedule IPI. Full/contended
inbox publication retains the pending result and increments backpressure;
the owner also scans pending slots, so the final wake is not dropped. TID,
slot, owner and wait generation are checked before touching a saved frame.
A migrated group carries its pending slots, while old-owner inbox records are
rejected. Remote close marks the process closing and sends a reschedule IPI;
its executing CPU finalizes exit before a later reap can free the address space
or stacks. See the
[scheduler foundation receipt](../work_log/af29c5e4_f24_core_local_scheduler_and_wake_inbox.md).

### Address spaces and page reclamation

`core/tlb_rendezvous.hpp` supplies a bounded identity/generation registry.
Every allocated user root receives a non-reused identity. CR3 switches flush
the departing context before registry residency changes; there are no PCIDs or
global user mappings. Retiring/quarantined roots cannot be selected again.
Whole-address-space destruction retains all references and charges until every
resident CPU has switched away or a matching independent offlining proof has
been recorded. See the
[retirement receipt](../work_log/795599d0_f24_address_space_retirement_rendezvous.md).

Per-page unmap, VM permission changes, COW publication and empty table removal
reserve a new address-space generation, clear the old entry, then send
full-context invalidation tickets to resident CPUs. A nonzero replacement is
published only after every target acknowledges the detached entry. Full-context flushes are
the first implementation of range invalidation; they are conservative but
correct for the current no-PCID profile. `core/tlb_mailbox.hpp` binds request
root, identity and generation to a non-wrapping sequence. A failed flush or late
ACK for an overwritten request cannot authorize the new request. Consumption
is independent of the kernel gate and performs an actual local CR3 reload.

If an acknowledgement scan finds pending targets and the next clock sample
detects expiry, the initiator samples the same mailbox sequences once more.
This covers a target flushing while its initiator is descheduled. Only a
complete set of matching acknowledgements permits publication. The final
scan has no additional wait or retransmission. It observes completion at
the decision point and does not timestamp individual acknowledgements.

No removed data/page-table page is released before ACK. On invalidation timeout,
the paging operation restores the previous PTE, leaves its output parameter
unchanged and reports the existing resource failure. All old backing and table
pages remain retained. Because the new entry is never visible before ACK, a
failed operation cannot leave a cached translation to new backing or widened
permissions. Remote faults during the temporary hole recheck effective rights
after acquiring the gate; the existing fault path retries a now-valid access.
Genuinely zero entries and freshly zeroed intermediate tables are release-published;
x86 does not cache nonpresent entries (Intel SDM volume 3A section 4.10.4.3), so
this first publication has no fallible shootdown after exposing new backing.
This profile assumes no PCID and no global user mappings.
The live remote sys128 consumer covers exclusive image pages; COW fork/copyout
continue to require owner-local leases. A future remote COW consumer must also
recognize a transient nonpresent write fault against a now-COW leaf as a COW
retry; that expanded fault path is outside this qualification.
Empty-table pruning may defer reclamation while keeping
the empty table linked. Startup kernel mappings become immutable before AP
admission; failed bootstrap-map removal with multiple CPUs is rejected.

Grant unmap, global close, holder release and exec grant cleanup now detach
their complete selected mapping set while retaining all page/table references.
Any failed ACK restores the original mapping set before returning resources;
successful ACK of the whole set precedes all reference/charge release. Failed
unpublished-map rollback retains its VMA, internal map ID and actual installed
page charges for bounded reconciliation. Process destruction cannot discard a
root while its grant cleanup remains pending. See the
[grant reclamation receipt](../work_log/913cad38_f24_grant_reclamation_failure.md).

Copyout and bounded VM continuations reserve an identity-bound local mutation
lease before allocation, queued I/O consumption or publication. Admission
requires that every resident CPU is the owner CPU and reserves one non-wrapping
mapping generation. Foreign CR3 entry, fresh mapping, permission change and
retirement are rejected for the lease's lifetime. The owner may yield between
continuation batches; its process group cannot migrate, and other processes
remain schedulable. Nested operations on that CPU share the reserved generation
with a bounded depth. A purely local invalidation reloads CR3 directly and does
not consume mailbox capacity or wait for another CPU.

Consequently resource/counter exhaustion or unexpected foreign residency is
reported before copyout side effects or VM preparation, using existing errors.
Commit and rollback do not discover a new remote ACK failure halfway through
an already admitted operation. Fork holds leases for both parent and building
child; synchronous heap/thread page work and COW write faults use the same
admission. Worker reaping runs on the process's owner CPU and retains ownership,
stacks and charges when admission fails. No process record is discarded with
an outstanding lease. Only a matching independent offline proof may cancel
an unavailable CPU's lease; timeout alone cannot do so. This protocol relies
on the current process-group placement and must be revisited before concurrent
execution of one address space on several CPUs is enabled.

The production page-table/allocator host probe covers unmap/protect timeout,
unchanged PTE/backing/accounting, retry after ACK, retirement, stale identity,
matching offlining proof and mailbox supersession. The local-lease checks also
cover blocked foreign entry/mutation, nested completion and stale generations.
See the [VM publication receipt](../work_log/5b348a7e_f24_vm_local_publication.md).

### Evidence boundary

The fixed SDK built and linked the complete kernel and user system. Real QEMU
11.1.3 TCG guests with 1, 2 and 4 CPUs reached Xshell. The 2/4-CPU logs show every
AP ready and entering user execution. Normal child exit, blocking sleep,
read-only user fault, supervisor continuation and exact resource-baseline
recovery passed in each profile. This is the bounded flow in
`tests/smp_runtime_guest.py`, not the full Gate B/C mixed-load suite. Explicit
migration stress, IRQ overflow, remote nonresponse injection, network/display
mixed load and tail-latency qualification were not run in this module.
See the [runtime receipt](../work_log/563b7a20_f24_multicore_runtime.md).

A subsequent current-image four-CPU guest ran the existing thread core probe
and the ordinary SDK COW parent-exit probe once. Thread prepare/rollback,
join/detach/wait, mprotect, two generations of fork, child write after parent
exit and munmap all completed with exact free-page/task/completion recovery.
`tests/smp_vm_recovery_guest.py` binds these probes to the source manifest and
system/SDK artifacts. This adds that focused VM lifetime evidence, not the
remaining mixed-load or nonresponding-CPU qualification.

For single-page removal, the x86-64 adapter can detach the PT at its parent
when all 511 sibling entries are exactly zero. This includes checking for
hidden entries that still own backing. One full-context acknowledgement
then covers both the final leaf and that PT. Until the decision, the detached
PT retains the original leaf and its allocation. A failed flush restores
the parent without publishing an output page. Detach-only calls retain their
table as before. Pruning upper levels still uses separate invalidations.
The 10 ms bound applies to each wait after IPI dispatch. A first missing-ACK
sample is printed on leaving the kernel gate after page-table rollback.

# F24 x86-64 SMP foundation contract

Status: **BSP core-local state, wake inbox and address-space retirement
rendezvous implemented; host checks passed, guest qualification not run**
(2026-12-06).

This contract defines the reusable concurrency
boundary that the scheduler, virtual-memory, IPC, interrupt and resource
lifetime implementations must share. It does not enable SMP, add a syscall,
change an existing ABI, or qualify a multi-CPU guest. The current mainline
remains a single-CPU x86-64 profile; all implementation and guest results for
that profile keep their existing scope.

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

## 12. Current implementation and next module

`core/scheduler_core.hpp` provides owner-local current thread/process, scan
cursor, CPU accounting, idle flag and a non-wrapping scheduler sequence. The
x86-64 adapter instantiates only CPU 0. Ready selection and direct IPC handoff
check that the selected thread belongs to this CPU. The ready set remains the
existing object-table scan; migration and AP run queues are not implemented.

Every blocking entry advances a per-thread wait generation. Existing
`ready_with` callers publish a bounded wake record containing slot, non-reused
TID, owner CPU, wait generation and terminal result. The owner validates the
record before accessing the saved frame or releasing its pin. A duplicate,
closed waiter, later wait or reused thread slot cannot receive an old result.
The BSP drains synchronously to preserve existing IPC and readiness behavior.

The 32-record inbox supports concurrent producers through an acquire/release
try-lock. Full, contended, invalid, wrong-CPU and sequence-exhausted publication
return distinct results without changing the queue. Consumers release the lock
before any thread or pin operation, and a drain is bounded by inbox capacity.
The current serialized BSP path cannot normally fill or contend its own inbox;
violating that assumption fails closed with an explicit scheduler diagnostic.
Future remote producers must retain/authorize the source and thread identity,
handle failed admission, and arrange IPI delivery. The queue does not protect
object-table lookup, publish a remote wait predicate, or make current teardown
safe on multiple CPUs. Those remain prerequisites to enabling an AP.

The production inbox passed concurrent host-producer tests; the extracted
production arm/delivery path passed stale/duplicate/close/reuse and existing
IPC deadline/process-wait checks, including ASan/UBSan. Kernel objects compile
with the existing strict host checks. These results are **not** Gate A in full
or a linked/booted kernel qualification. See
[implementation receipt](../work_log/af29c5e4_f24_core_local_scheduler_and_wake_inbox.md).

### Address-space retirement module

`core/tlb_rendezvous.hpp` now supplies a bounded address-space registry. Each
created user root receives a non-reused identity; retirement records that
identity, its generation, the target CPU set and one absolute monotonic
deadline. Registry metadata uses an acquire/release try-lock. It does not
serialize unrelated page-table mutation or enable remote CPU execution.

The real x86-64 CR3 switch is performed before changing CPU residency. The
current profile has no PCID and no global user mappings, so this switch also
invalidates the departing user context. A retiring or quarantined root cannot
be selected again. A successful switch away acknowledges that CPU's retirement
target; merely receiving an IPI, presenting the right generation, or failing a
flush does not. An independent platform offlining proof must match the CPU's
incarnation; re-online/hotplug is unsupported.

`destroy_task` starts retirement before any teardown. Pending/expired
rendezvous keeps the process, threads, CR3, page charges and page tables intact
and schedules a later reap. Retries preserve the first deadline. Expiry moves
the registry entry to quarantine; a later verified flush/offlining can allow a
subsequent cleanup attempt. `destroy_address_space` claims reclamation only
after every target is acknowledged, then releases data/page-table pages and
retires the registry entry. Constructor rollback and boot self-check roots
never ran and retire immediately. Unsafe direct destruction is an invariant
failure, not a successful-looking zero-page reclamation.

This module protects **whole-address-space destruction**. Ordinary per-page
unmap/protect, COW publication and table pruning still have their original
single-CPU invalidation paths. They are not SMP-safe by this change and must
join a range/permission-reduction rendezvous before AP admission. The platform
adapter currently registers only the BSP; remote ACK, timeout and offline cases
were tested through the production registry and real host-backed page tables,
not hardware IPIs. See the
[retirement receipt](../work_log/795599d0_f24_address_space_retirement_rendezvous.md).

Remaining modules are AP/current-CPU selection, IPI and migration integration;
range invalidation/permission-reduction rendezvous; cross-CPU exit/revoke and
finalization; timer/interrupt integration; and 2-vCPU then 4-vCPU qualification. F24 and D6 remain
open. All 1/2/4-vCPU guest runs for this change are **NOT_RUN**. No public ABI,
syscall, SDK layout or CPU-count capability was added.


### Normalized platform input

The shared BIOS ISO-file/disk loader now supplies explicit boot_info v3 CPU
topology, with all raw ACPI reads and checksums confined to the loader. MADT
hardware IDs are validated, unique and bounded at four; unsupported x2APIC or
overcapacity is not silently truncated. The kernel preserves old v1/v2 input
and display behavior. This input is not AP admission: startup, per-CPU exception
state and synchronized runtime paths still have to consume it. The same record
has a separately validated DMA-remapping description for F27. See the
[boot receipt](../work_log/f8770223_f24_bios_platform_topology.md).

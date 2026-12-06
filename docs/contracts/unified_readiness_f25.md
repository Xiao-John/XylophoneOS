# F25 unified readiness and cancellation: interface contract

This is a design contract for future implementation, not an implemented API or
qualification. F25 remains open. It allocates no syscall, wire field, public
structure, event bit, or SDK capability. Any public interface must first follow
the [ABI registry](abi_registry.md); existing behavior remains authoritative.

## Starting point and scope

| Source | Existing boundary | F25 requirement |
|---|---|---|
| Files, pipe, Net2 descriptors | [Net2 poll](net_readiness_pages.md) and [pipe snapshot](pipe_status_v1.md): observation is not reservation; socket negative freshness can be unknown | Combine supported descriptors without disguising unknown or unsupported as not-ready. Preserve descriptor and open-description identity across close/reuse. |
| IPC | [IPC v1](ipc_v1.md) wait set covers endpoint readiness and consuming notifications; capacity is eight, insufficient output does not consume | Preserve authorization, notification consumption and closed-source semantics. A readiness probe must not silently consume a notification. |
| Timer | [POSIX timers](posix_timers.md) are libc objects; existing notification and overrun rules apply | Define a separate waitable adapter before exposing a timer as a source. Do not imply existing POSIX timers are already waitable. |
| Device completion | [IRQ event](irq_event.md) has explicit sequence and acknowledgement, and narrow hardware scope | Preserve ownership, sequence and acknowledgement; observation is not an ACK, device reset or completion of DMA. |

The mechanism supplies general waiting and ownership; service policy, device
protocol and data handling remain in user space under C20/C28. The supported
source types, rights, capacity and adapter-specific events must be explicitly
negotiated. Failure to support one source is not an empty result. Current
`pthread_cancel` remains unsupported; F25 cancellation is an explicit operation
on a wait, not POSIX cancellation or signal delivery.

## Identity, registration and lifetime

A registration binds an authenticated owner, source identity and generation,
requested events, and a unique registration identity. A descriptor adapter
also binds the original descriptor and open description. Numeric FD, slot,
pointer or PID alone is insufficient authority or identity. Concurrent close,
revoke, successful exec, exit, source removal and reuse must not redirect an
old event, request, or cancellation to a replacement object. A stale registration
is retired or reports its source-specific closed/invalid condition; it cannot
authorize access to the new object. Failed exec retains the old state.

Each wait has a distinct non-reused identity and a single owner-authorized
terminal result. Registration and wait capacity are bounded and observable;
identity exhaustion fails closed rather than wrapping. Admission validates all
sources, rights, output buffer validity and resources before publishing a wait. Failure
rolls back references and registrations without consuming events or changing
source state. An implementation must define and test cleanup for partial
adapter failures and deferred release, including process death and service restart.

## Publication, observation and races

For each source, checking its predicate and arming the waiter must have a
documented linearization protocol: an event published between the initial
check and blocking must either be observed or cause a wake. A sequence/recheck
protocol or an atomic check-and-enqueue can satisfy this; merely polling a
stale snapshot cannot. Under SMP, visibility and reference lifetimes require
acquire/release synchronization and safe lock ordering. Wakes may be spurious;
the waiter rechecks identity, rights, predicate and the original deadline.

Level readiness is a snapshot, not a reservation or a promise that subsequent
I/O succeeds. A positive result may coexist with EOF, close or an error according
to the source's existing contract. Negative results require a fresh observation
of every requested source; unavailable, stale, contended or unsupported state
is explicitly unknown/error, never fabricated as empty. A positive observation
must not be delayed indefinitely by an unrelated unknown source. Readiness is
distinct from completion, and an already committed operation is not undone by
cancelling a wait. Late replies are bound to the original source and wait
generation, consumed at most once, and never automatically replay side effects.

Finite waits use one absolute monotonic deadline across registration, scans,
service requests and retries, in accordance with [time domains](time_domains.md).
Immediate, finite and infinite waits have distinct representations. For races
between readiness, cancellation, close and expiry, the implementation must
define one serialization point per wait: only the first committed terminal
transition wins, with its precise result. Cancellation after completion reports
that it did not cancel; it cannot retroactively consume or undo a result. A
deadline already expired at the serialization point cannot be extended by a
retry. Source-specific committed events and acknowledgement obligations survive
wait cancellation according to their existing contracts.

## Backpressure and resource recovery

The source owns its existing queue and capacity: observing readiness grants no
extra queue space, and a full queue must return its real backpressure result.
Notifications may merge only as their own contract permits; non-coalescible
completions must not be silently dropped. If a bounded output buffer cannot fit
the selected result, delivery must report insufficient capacity without partial
consumption; any fairness or ordering
guarantee must be specified and tested. Service failure and uncertain request
outcomes remain distinguishable from clean timeout. Event publication, timeout,
cancel, close and exit must each release wait-owned references exactly once;
outstanding device/DMA ownership is governed by its own reset and isolation rules.

## Staged acceptance

1. Specify each adapter's authority, identity, event meaning, freshness,
   consumption, bounded capacity and cleanup before allocating an ABI.
2. Deterministic host tests exercise check/arm interleavings, spurious wake,
   deadline boundaries, cancellation versus delivery, insufficient buffers,
   resource exhaustion and rollback, close/reuse, late reply and service death.
3. A matching SDK, image and guest fixture must exercise mixed descriptor, IPC,
   timer and device sources, unauthorized access, backpressure, recovery and
   repeated resource-baseline return. The exact supported profile is reported.
4. Once F24 permits it, repeat the race and lifecycle matrix on multiple CPUs;
   separately retain the single-CPU regression. No SMP result is inferred from
   a host model or a single-vCPU guest.

F25 implementation, mixed-source host and guest tests, SMP tests and performance
measurements are **NOT_RUN** for this contract. Existing qualification remains
bound to its own source, SDK, image, and stated scope.


## Implemented descriptor progress slice

The existing glibc Net2 `poll` bridge now bounds each blocking scan to one
shared polling tick, preserving the original absolute caller deadline and
retained read-only query identity. Delayed pipe data, write capacity, EOF and
FD replacement can therefore be observed while a socket reply remains pending.
The implementation and direct production-code host checks are recorded in
[ed44cb8d](../work_log/ed44cb8d_f25_mixed_readiness_scan_progress.md).

This is progress for the existing descriptor adapter. Unified IPC, timer and
device registration, explicit wait cancellation and the mixed-source/SMP guest
gates above remain open. It introduces no public ABI or cancellation behavior.

## Native IPC/timer/cancellation implementation

The [native mixed-wait subset](mixed_wait_native.md) now provides a callable
SDK context combining authenticated endpoint readiness, one-shot monotonic
timers and explicit per-wait cancellation. It uses the existing native wait set
and a private cancellation notification, preserves non-consuming IPC readiness,
and defines bounded delivery and one terminal result per wait. Production-code
host tests and a native consumer are included. The notification adapter additionally
retains consumed badge bits across cancelled/expired waits, short outputs and
source close, with explicit delivery/discard ownership. The
[device/descriptor adapters](mixed_wait_adapters.md) now combine authenticated
sys112 IRQ observations and real glibc open-description leases with that same
wait. They preserve explicit ACK, unknown negative readiness and the original
deadline through bounded probes. The documented unsupported source profiles,
combined guest and SMP qualification remain separate F25 work.

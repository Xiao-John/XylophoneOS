# F25 device IRQ and glibc descriptor adapters

This extends [native mixed wait](mixed_wait_native.md) using existing kernel
and libc interfaces. It adds no syscall, wire operation, event bit, IPC field
or error number. Rebuild the native C++ header and matching archives together:
`context`, `result` and terminal `client` storage have grown. Native device support is in the
existing `mixed_wait.cpp`; `src/ports/glibc/mixed_wait_fd.cpp` is built only into
glibc native support, with its declaration in `<xos/mixed_wait_fd.hpp>`.

## Device IRQ ownership and acknowledgement

`context::add_device_irq(event_token, acknowledged, registration)` binds a
borrowed sys112 event token and its current acknowledged sequence. The kernel
authenticates owner, token and acknowledged sequence through
`device::irq_wait(token, acknowledged, 0, output)` before registration succeeds.
Tokens do not recycle; a reported generation is retained and checked on subsequent
observations. Returned token, generation, sequence and IRQ attributes are
validated. Foreign/stale tokens, malformed results and exhausted local capacity
fail before publishing a registration.

An IRQ-ready event carries its sequence in `event.value`. The immediate native
wait observes the masked pending IRQ without acknowledging it. Existing
`device_timeout` on the immediate probe means no pending IRQ; other errors are
not negative readiness. Revoked/stale/closed tokens produce a persistent closed
registration and cannot redirect it to another device.

The consumer clears the device's interrupt cause and then explicitly calls
`acknowledge_device_irq(registration, sequence)`. Only a sequence delivered by
a successful whole `ready` batch is accepted. The kernel still validates the
actual current sequence. Failed ACK preserves the context's acknowledged cursor
and delivered sequence so the consumer can handle/retry the real error; success
advances it once. The context is the exclusive ACK coordinator while registered:
do not ACK separately and leave its acknowledged cursor stale.

Cancellation, expiry, short output, source removal and context close do not ACK,
reset the device, revoke its grant, or release DMA. Delivery is observation of
an IRQ, not completion of a device queue operation. Grant lifetime, cause
clearing, protocol, DMA/reset and quarantine remain the owning driver's duties
under [device authorization](device_authorization_v1.md). Both device-specific
context methods return the existing `device_*` domain; ordinary context methods
retain their IPC v1 error domain.

## Legacy UART event and real terminal worker

`add_irq_event(token, registration)` observes the existing sys83 COM1 token
using `sdk::irq_event(wait, token, 0)`. Admission authenticates the owner through
that native operation; foreign/retired tokens fail before registration. A
positive native sequence becomes an `irq_event` event, while native would-block
means empty. Once admitted, token retirement produces a persistent `closed`
event. This adapter returns process/thread errors in `result.domain=process`
and never ACKs or closes the borrowed IRQ. The existing driver remains the
exclusive cause-clearing/ACK owner. No new PIO or device authority is granted.

`src/user/services/terminal.cpp::receive_worker` is a production consumer. It
waits through this adapter, then passes the exact delivered sequence to the real
`uart_16550::driver::service_irq`, which drains FIFO into its bounded input queue
and ACKs after handling the cause. The worker's wait-ID publication and stopping
check share the service lock. Shutdown therefore either cancels that active
wait or prevents another from starting; cancellation racing committed readiness
is collected before the worker exits. The normal path joins the worker before
closing its private wait objects and the driver-owned IRQ.

A failed cancellation wake remains a shutdown error. The service then retires
the original IRQ token to unblock the bounded probe path, rather than leaving
an infinite join. Cancellation never reads FIFO or acknowledges a pending
sequence. This consumer uses the same one-millisecond bounded observation
profile as sys112; it does not add IRQ to the kernel IPC wait set. The terminal
request/response wire protocol and UART driver cause/ACK policy are unchanged.

## Descriptors and open-description identity

`add_descriptor(context, fd, events, registration)` returns zero or a negative
libc errno without touching TLS. It uses the real glibc nonblocking
`__xos_file_poll_lease_acquire/current/release` operations, retaining the original
open description until removal/context close. An acquisition under table-lock
contention returns `-EAGAIN` with no registration; an explicit retry can acquire
the descriptor's then-current identity.

The adapter accepts `POLLIN`, `POLLOUT`, and unconditional error/hangup/invalid
conditions. It supports the existing Files descriptions, pipe endpoints and
pipe stdio routes, Net2 socket readiness pages, and authenticated terminal
descriptions for `POLLIN`. Admission performs a non-consuming support/identity
probe for direct sources; terminal admission retains the lease without sending
a request. Terminal `POLLOUT`, unsupported console routes and socket profiles
without a readiness page fail explicitly. It does not create a new socket query
or replay a service request to manufacture an answer.

Each observation checks the numeric FD's relation to the retained description
both before and after the source query. Close/reuse yields `POLLNVAL` for the
old registration, even when a replacement is ready; an observed invalid
registration remains invalid until removed. Subsequent `dup` cannot revive it.
The lease prevents the old object slot from being reclaimed for a new description.
The adapter never closes the caller's FD.

The private `__xos_net2_poll_description` helper reuses the existing pipe and
Net2 readiness logic. Pipe probes preserve bytes and interpret peer closure as
the existing read-EOF/hangup or write-error condition. Files retain their ordinary
poll semantics. Socket snapshots retain authenticated service/route generation
and sequence validation. A negative page sample must be strictly newer than
the `start()` clock sample; old/equal samples or a contended table/page return
unknown (`-EAGAIN`), never fabricated emptiness. Positive observations remain
snapshots, not I/O reservations.

Lease release follows the existing bounded poll teardown: it queues a counted
release without entering a blocking close/RPC. The next ordinary FD operation
drains a final deferred close; process exit is the fallback. Until then the
counted lease keeps its object slot and native reference alive. This can defer
peer EOF, and is not immediate remote close. Removal/cleanup queues each retained
reference exactly once, including FD replacement and contended teardown.

## Terminal readiness and pending reply ownership

The terminal adapter uses the existing terminal-v2 `wait_readable` operation 15
with service deadline zero. `terminal::probe_readable(client, readiness)` tries
raw send/receive once, without a channel wait. A full send has not accepted a
request and does not advance its wire sequence. After acceptance, the client
retains `readiness_sequence` until exactly that response arrives; an empty
receive returns would-block. A complete response is checked for size, version,
sequence, reserved field, zero payload and the existing readiness/error domain.
The service probes its actual UART input queue without reading it or ACKing IRQ.

The glibc bridge publishes a local monotonic query epoch before attempting a
send. Every descriptor captures the current epoch at `start()` and records which
newer reply it has observed. A reply to an older wait may synchronize the response
channel, but cannot prove readiness or emptiness for the new wait. Epochs do not
depend on different clock ticks. Aliases can each observe the same fresh reply
once; a later scan starts/progresses a new query. Ordinary I/O invalidates the
cached observation. The epoch fails closed on exhaustion and is never a wire
field or a substitute for the authenticated session sequence.

There is at most one pending terminal query per serialized session. One probe
can drain an old reply and try one fresh query: at most one send and two receive
attempts, with no blocking channel wait. A busy session, a full send or a delayed
reply is unknown (`-EAGAIN`), so it neither delays another ready source nor creates
a false negative. These attempts share the mixed wait's original deadline and
bounded probe interval. Terminal input is consumed only by the ordinary read API.

Cancellation, expiry, `output_full`, descriptor removal and context close leave
an accepted query owned by the terminal client. They do not close its channels
or replay its request. `terminal::settle_readiness(client, absolute_deadline)`
drains that exact read-only reply before an ordinary exchange uses the next
sequence. Its timeout preserves the pending query. The glibc read/write/mode
bridge, fork preparation and exec descriptor capture use this barrier; finite
fork/exec barriers retain the same original deadline before deriving/exporting
the pair. A failed prepare exports no unsynchronized next sequence. Final
terminal-owner close explicitly tears down the session and its pending reply.

Malformed replies and transport loss close the invalid session and return real
errors (`-EIO`/`-EPIPE` at the descriptor boundary); later calls do not reconnect
or replay. A complete service error remains its original mapped error. Existing
FD lease checks before and after the probe still govern numeric FD reuse, and
an invalid registration remains `POLLNVAL` even if a live alias is duplicated
back onto that number. This adds a native mixed-wait surface; it does not change
the existing libc `select`/`poll` support matrix or grant a terminal session.

## Blocking, errors and bounded output

These interfaces do not add device/FD sources to the kernel IPC wait set. With
either adapter present, each native wait is capped at the earliest of the
original absolute caller deadline, an armed timer, or the next one-millisecond
probe boundary. IPC notifications and explicit cancellation can wake it earlier.
No blocking service exchange or blocking FD-table lock executes in a probe.

An IRQ published between probe and native arm remains pending until explicit
ACK, so it is observed on the next probe. Pipe and socket sources use their
existing level semantics; another consuming thread may change readiness before
the consumer acts. This is bounded observation, not an atomic cross-object
kernel enqueue or a hardware latency guarantee. Scheduling delay can add to the
probe interval. Pure IPC/notification/timer contexts keep their event-driven path.

Every scan visits all sources. Other ready sources are delivered even if one
probe is unknown or failed. With no positive event, a hard source failure returns
`failed`; an immediate unknown result returns `failed/-EAGAIN`. A finite wait
retries unknown state only within its original budget and reports that unknown
error if still unresolved at expiry. `result.domain` distinguishes `ipc_v1`,
`device` and negative descriptor errno, and `result.registration` identifies a
failing source. Deadline expiry never asserts that an unobserved source is empty.

The existing seven-source bound and whole-batch `output_full` behavior apply.
Wait cancellation/output refusal neither reads a pipe, receives an IPC call,
disarms a timer, loses buffered notification bits, nor acknowledges an IRQ.
Only successful event delivery advances one-shot timer/notification delivery
state; device ACK remains a separate explicit call.

## Evidence and current boundary

`tests/f25_mixed_wait_adapters_host.py` links the actual mixed-wait implementation,
glibc FD adapter, FD/session/Net2 C code and terminal native support. It replaces
kernel traps, not descriptor leases or the FD table. The consumer combines pipe,
endpoint, notification, timer and device IRQ, cancels the first wait, recovers a
short output batch, then normally reads/replies/ACKs. It also checks actual FD
reuse, preemption while the real FD-table lock is held, deferred releases,
original probe deadlines, device revocation and unsupported-source rejection.
The Net2 host fixture exercises the new private helper's positive and stale/fresh
negative page paths without an RPC. The native pthread consumer includes an
actual pipe and application notification in addition to IPC/timer/cancellation.

`tests/f25_terminal_fd_host.py` links the same production layers plus the actual
terminal native client. It covers cancelled/delayed replies and fresh query
epochs, whole-output refusal, FD aliases/reuse, real terminal-lock contention,
ordinary read/write ordering, finite fork/exec handoff barriers, transport and
sequence failures, and request-queue backpressure. The existing native consumer's
`--terminal` mode runs under the authenticated tty launcher and reads an injected
UART byte only after the mixed-wait descriptor event.

Remaining adapter scope is explicit: terminal output readiness, arbitrary
DMA/completion queues, socket profiles without a readiness page, and
cross-process contexts are not adapters here. There is no fully event-driven
kernel FD/device wait-set ABI.
Full matching SDK/guest and SMP qualification remain unrun; deterministic host
trap injection is not hardware, scheduler, or weak-memory proof.

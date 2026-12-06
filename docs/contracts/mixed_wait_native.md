# F25 native mixed wait: IPC, notifications, timers and cancellation

## Delivered API and compatibility

`<xos/mixed_wait.hpp>` exposes `xos::mixed_wait::context`; implementation is
`src/user/sdk/mixed_wait.cpp`. It is linked into ordinary/threading `libxos.a`
and glibc's native `libxos_terminal.a`. Existing header export paths include the
new header. There are no new syscalls, IPC operations, wire fields or changes to
existing `poll`, notification, timer, IRQ or POSIX cancellation interfaces.

This is a callable native SDK subset of [F25](unified_readiness_f25.md): owned
IPC endpoint readiness, consuming application notifications, one-shot absolute
monotonic timers, and explicit same-process cancellation of one wait.
It additionally supports [leased glibc descriptors and device IRQs](mixed_wait_adapters.md).
Passing a notification as an endpoint is rejected by the kernel, rather than consumed or
reported ready. `open()` checks the existing IPC endpoint/deadline/notification/
wait-set feature bits and returns `ipc_v1_error::unsupported` if unavailable.

## Authority, identity and ownership

A context belongs to the process that opens it. The caller keeps the object and
output buffers alive, does not copy it, and quiesces all users before destruction.
It is not inherited as a usable context across fork or exec; a child creates its
own context. A source registration is authorized by the existing kernel handle:
endpoint registration requires receive rights. No numeric FD, pointer, source
slot or caller-supplied badge creates authority.

Application notifications require existing wait rights and keep their caller-owned
handle. An attached notification has one logical consuming registration: callers
must not also directly wait on it, attach an alias in another registration, or
have another waiter consume the same underlying object. The existing ABI has no
notification-object identity query with which to reject distinct aliases; the
same handle cannot be registered twice. This is a consumption ownership rule,
not authority created by a caller-supplied identity.

Registration IDs and wait IDs are separate, monotonic 64-bit generations within
the context, retained across close/open. Removed slots do not reuse an ID;
exhaustion fails closed. Endpoint registrations bind the kernel wait-set source
ID to the original object. Close produces a `closed` event for that registration;
replacing a handle cannot redirect it. The endpoint handle remains caller-owned.
Timers bind a registration to an absolute monotonic nanosecond value; this is a
local one-shot timer adapter, not a POSIX timer or signal.

At most seven application sources are registered. One eighth kernel wait-set
slot is reserved for private cancellation. A timer needs no additional kernel
handle. The context owns one wait-set handle and two handles to its cancellation
notification (wait/manage owner plus a self-delegated signal-only handle with
badge 1). Kernel object/handle/tree quotas still apply; the module raises none.
Initialization failure closes partially created objects, preserving handles
for explicit `close()` retry if cleanup itself fails.

## Calls and terminal results

| Call | Behavior |
|---|---|
| `open()` / `close()` | Acquire/release private objects. Close rejects an uncollected active wait or undelivered buffered notification bits. Caller-owned sources are never closed. |
| `add_endpoint(handle, id)` | Register authenticated, non-consuming queued-call readiness; duplicate registration of the same handle is refused. |
| `add_notification(handle, id)` | Register an authenticated consuming notification. A delivered notification event carries its coalesced badge bitset in `value`. |
| `add_timer(absolute_ns, id)` | Register one timer, disarmed only after successful event delivery. Zero is already due; infinity is not a timer value. |
| `add_device_irq(token, acknowledged, id)` | Observe a borrowed authenticated sys112 IRQ token; does not acknowledge it. This method returns existing `device_*` errors. |
| `acknowledge_device_irq(id, sequence)` | Explicitly ACK the last successfully delivered IRQ sequence after the consumer clears its device cause. Returns existing `device_*` errors. |
| `add_irq_event(token, id)` | Observe an existing authorized legacy sys83 COM1 IRQ without ACK; returns existing process/thread errors. Its UART owner services and ACKs the delivered sequence. |
| `add_descriptor(context, fd, events, id)` | glibc-only free function in `mixed_wait_fd.hpp`; retains the original open description and returns negative libc errno on failure. |
| `remove(id)` | Remove exactly that generation. Unknown/stale IDs and removal with undelivered buffered notification bits are rejected. Unconsumed kernel bits remain on the caller-owned notification. |
| `discard_notification(id)` | Explicitly abandon buffered bits for that generation, allowing removal/close. Does not query, drain or close the kernel notification. |
| `start(absolute_deadline, id)` | Allocate one wait identity. Zero means immediate and `UINT64_MAX` infinite; finite values use the signed nonnegative clock range. |
| `wait(id, events, capacity)` | One collecting thread per wait. Returns a typed terminal result and a bounded event batch. |
| `cancel(id)` | Another thread in the owning process may commit cancellation and wake the native wait. Stale/completed IDs do not cancel another wait. |

Registration cannot change while a wait is active. Every successful `start`
must be collected with `wait` before reuse or close, including a pre-cancelled
wait. Invalid collection arguments or a competing second collector are rejected
without taking over the active wait.

A short acquire/release lock serializes readiness delivery, cancellation and
expiry. Blocking IPC waits execute outside it; operations under it are clock,
registration, signal or immediate native queries. The first committed terminal
transition wins. Successful cancellation signals the private notification while
holding this lock, then publishes `cancelled`; the awakened collector cannot
arbitrate before publication. Failed signaling is returned as an error, not
reported as successful cancellation. A finite deadline already expired at the
serialization point commits `timed_out`; a late cancellation reports timeout.

Results are `ready`, `cancelled`, `timed_out`, `not_ready` (immediate empty),
`output_full`, or `failed`, with the original wait ID. Context/native wait errors use
the existing `ipc_v1_error` domain. A batch contains endpoint-ready, notification,
closed, timer, device-IRQ and descriptor-ready events with their registration IDs. Closed sources remain
observable until removed. Delivered one-shot timers remain registered but disarmed.
`result.domain` identifies IPC v1, device, process/thread or negative descriptor errno when a
failure is returned; `result.registration` identifies the failing source, or
zero for a context/native wait failure. Source errors retain their existing
values. A positive source may be delivered while another source is unavailable.

## Native blocking and consumption

Each scan makes an immediate `wait_set_wait` and checks timer deadlines. If
nothing is ready it blocks in that same native wait set until the earlier of
the original caller deadline and earliest armed timer, or until IPC/cancellation
wakes it. The kernel atomically rechecks level readiness when arming, closing
the check/arm gap. Wakes are hints; the collector rechecks predicates, identities
and the original absolute deadline. Endpoint/notification/timer-only contexts
have no polling quantum. Registered descriptor/device probes additionally cap
each native wait at a one-millisecond absolute reprobe deadline; see the adapter
contract for level persistence, negative freshness and unknown results. No
relative timeout restart occurs. Readiness does not reserve or receive a queued call.

Endpoint observation is non-consuming. A native notification wait consumes its
badge bits, so the context retains **every successful native return**, including
the blocking return, before collecting cancellation, expiry or output failure.
One fixed 64-bit pending slot per notification OR-coalesces those bits under the
notification's existing semantics; this is not a counted event queue. Cancellation
does not discard that slot, receive an endpoint message, disarm a timer or
acknowledge a device. Stale private cancellation bits alone are drained before a
new wait starts. Do not mutate the context's private handles or wait set.

Notification delivery clears the pending slot only when the entire selected
batch fits and `ready` wins terminal arbitration. A caller receiving cancellation,
timeout or `output_full` can start another wait and collect the retained bits.
If a notification closes after its bits were consumed, buffered bits are delivered
first, and its persistent `closed` event follows on the next wait. A close before
kernel consumption retains only the kernel's existing closed semantics; the SDK
does not invent data the kernel did not return. `remove` and `close` return `busy`
while buffered bits remain, requiring successful delivery or explicit
`discard_notification` first. Process destruction remains final teardown.

Output capacity is bounded at seven. If the selected events do not fit, the
result is `output_full` with `required` and zero delivered events; endpoint state,
due timers and buffered notification bits remain available. A caller can start a new wait with a larger
buffer. All sources and their quotas remain owned until explicit removal/close
or process teardown. As with ordinary C++ APIs, the caller supplies valid memory;
this user-space API does not probe arbitrary pointers as a kernel syscall would.

## Consumer and verification

`tests/fixtures/f25_mixed_wait_probe.cpp` is an actual native pthread consumer:
it waits for an IPC call, then receives/replies normally; waits for a timer and
a real thread's application notification; recovers notification bits after a
short output batch; reads a real pipe after descriptor readiness; and has a
second thread cancel an infinite wait with the pipe still registered. It requires
matching glibc native support. For a rebuilt glibc C++ profile, the existing builder can link it:

```sh
python3 scripts/build_glibc_program.py --sdk "$XOS_GLIBC_SYSROOT" \
  --profile "$XOS_GLIBC_CXX_PROFILE" --cxx \
  --include-dir "$XOS_NATIVE_INCLUDE" \
  --source tests/fixtures/f25_mixed_wait_probe.cpp --output "$XOS_F25_PROBE"
```

`XOS_NATIVE_INCLUDE` is the matching native support build's `include` directory
containing only exported `xos/` headers. The profile must bind the rebuilt
`libxos_terminal.a`. This command is a reproduction path, not a guest pass.
With `--terminal`, run the same consumer through the authenticated tty launcher.
It also registers terminal FD0 during cancellation, then prints
`F25_TERMINAL_WAIT_READY`; a guest harness supplies `T`, and the consumer waits
for the descriptor event before reading that byte normally. A timer bounds this
input stage. This optional path has been target-compiled; guest execution remains
separate from the host production-code checks.

The production implementation is exercised by `tests/f25_mixed_wait_host.py`
against a modeled native syscall boundary, including check/arm publication,
IPC/timer/notification batches, cancellation vs readiness/expiry, stale identities,
notification retention across native blocking returns, output backpressure and
source close, explicit discard, denied source rights, initialization
rollback and cleanup. Native implementation and consumer compile checks also
passed. Guest execution, full SDK rebuild and SMP qualification remain unrun;
the deterministic host fixture is not a kernel or weak-memory proof.

The native C++ context layout grows to hold notification retention state. Rebuild
callers with the matching header and SDK archive; this additive source API is
not a promise of binary layout compatibility for previously compiled contexts.
Kernel syscall numbers, wire layouts, error values and old SDK calls are unchanged.

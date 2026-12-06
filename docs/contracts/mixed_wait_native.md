# F25 native mixed wait: IPC endpoints, timers and cancellation

## Delivered API and compatibility

`<xos/mixed_wait.hpp>` exposes `xos::mixed_wait::context`; implementation is
`src/user/sdk/mixed_wait.cpp`. It is linked into ordinary/threading `libxos.a`
and glibc's native `libxos_terminal.a`. Existing header export paths include the
new header. There are no new syscalls, IPC operations, wire fields or changes to
existing `poll`, notification, timer, IRQ or POSIX cancellation interfaces.

This is a callable native SDK subset of [F25](unified_readiness_f25.md): owned
IPC endpoint readiness, one-shot absolute monotonic timers, and explicit
same-process cancellation of one wait. Application notification consumption,
descriptors and device completions are not adapters in this version. Passing a
notification as an endpoint is rejected by the kernel, rather than consumed or
reported ready. `open()` checks the existing IPC endpoint/deadline/notification/
wait-set feature bits and returns `ipc_v1_error::unsupported` if unavailable.

## Authority, identity and ownership

A context belongs to the process that opens it. The caller keeps the object and
output buffers alive, does not copy it, and quiesces all users before destruction.
It is not inherited as a usable context across fork or exec; a child creates its
own context. A source registration is authorized by the existing kernel handle:
endpoint registration requires receive rights. No numeric FD, pointer, source
slot or caller-supplied badge creates authority.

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
| `open()` / `close()` | Acquire/release private objects. Close rejects an uncollected active wait. Caller-owned endpoints are never closed. |
| `add_endpoint(handle, id)` | Register authenticated, non-consuming queued-call readiness; duplicate registration of the same handle is refused. |
| `add_timer(absolute_ns, id)` | Register one timer, disarmed only after successful event delivery. Zero is already due; infinity is not a timer value. |
| `remove(id)` | Remove exactly that generation. Unknown/stale IDs are rejected. |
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
`output_full`, or `failed`, with the original wait ID. Native/setup errors use
the existing `ipc_v1_error` domain. A readiness batch contains endpoint-ready,
closed, and/or timer events with their registration IDs. Closed sources remain
observable until removed. Delivered one-shot timers remain registered but disarmed.

## Native blocking and consumption

Each scan makes an immediate `wait_set_wait` and checks timer deadlines. If
nothing is ready it blocks in that same native wait set until the earlier of
the original caller deadline and earliest armed timer, or until IPC/cancellation
wakes it. The kernel atomically rechecks level readiness when arming, closing
the check/arm gap. Wakes are hints; the collector rechecks predicates, identities
and the original absolute deadline. There is no sleep/polling quantum and no
relative timeout restart. Readiness does not reserve or receive a queued call.

The only consuming wait-set source is the context's private cancellation note.
Cancellation never receives an endpoint message, disarms a timer or acknowledges
a device. A cancelled wait can therefore leave business readiness for the next
wait. Stale private wake bits are drained before a new wait starts. Do not attach
business notifications to this private wait set or mutate its private handles.

Output capacity is bounded at seven. If the selected events do not fit, the
result is `output_full` with `required` and zero delivered events; endpoint state
and due timers remain unchanged. A caller can start a new wait with a larger
buffer. All sources and their quotas remain owned until explicit removal/close
or process teardown. As with ordinary C++ APIs, the caller supplies valid memory;
this user-space API does not probe arbitrary pointers as a kernel syscall would.

## Consumer and verification

`tests/fixtures/f25_mixed_wait_probe.cpp` is an actual native pthread consumer:
it waits for an IPC call, then receives/replies normally; waits for a timer; and
has a second thread cancel an infinite wait. It requires a matching threaded
SDK. For a rebuilt glibc C++ profile, the existing builder can link it:

```sh
python3 scripts/build_glibc_program.py --sdk "$XOS_GLIBC_SYSROOT" \
  --profile "$XOS_GLIBC_CXX_PROFILE" --cxx \
  --include-dir "$XOS_NATIVE_INCLUDE" \
  --source tests/fixtures/f25_mixed_wait_probe.cpp --output "$XOS_F25_PROBE"
```

`XOS_NATIVE_INCLUDE` is the matching native support build's `include` directory
containing only exported `xos/` headers. The profile must bind the rebuilt
`libxos_terminal.a`. This command is a reproduction path, not a guest pass.

The production implementation is exercised by `tests/f25_mixed_wait_host.py`
against a modeled native syscall boundary, including check/arm publication,
IPC/timer batches, cancellation vs readiness/expiry, stale identities, output
backpressure, denied source rights, unsupported notifications, initialization
rollback and cleanup. Native implementation and consumer compile checks also
passed. Guest execution, full SDK rebuild and SMP qualification remain unrun;
the deterministic host fixture is not a kernel or weak-memory proof.

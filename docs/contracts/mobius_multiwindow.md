# Mobius copied multiwindow profile

This profile uses the deployed Interactium user-space service and its existing
wire version 1. The F29 shared-upload extension below adds explicitly negotiated
user-space operations; no syscall, display action or reserved field is repurposed.
The final scanout remains one exclusive display-v1 client.
Applications have separate authenticated IPC sessions and private RAM; the
compositor consumes privately snapshotted pixels, never client virtual addresses.

## Authority, compatibility and bounds

The service accepts at most four explicitly admitted sessions through sys84–86:
one desktop reservation and three application reservations. The
[desktop controller](desktop_admission.md) binds a grant to the child's PID and
image generation before first runnable; an ungranted peer is rejected before
occupying a slot. The kernel supplies the endpoint peer PID. A session token belongs to that peer and a window token
belongs to its session; putting another token in a request cannot grant access.
Create, configure, focus, frame submission, input retrieval, close and destroy
all check this ownership. Reconnecting creates a new session. Service exit or
successful exec revokes the endpoints; a new service PID cannot answer an old
session. The ordinary SDK client additionally checks both endpoint peers against
the service PID supplied by its controller, and checks reply sequence, session,
object, type, sizes and reserved fields.

The wire header remains 48 bytes, little-endian, with messages at most 4096 bytes.
Header flags and reserved fields are zero. Legacy capability requests are zero;
bit0 explicitly requests F29 shared uploads. Bits 1 through 3 opt into the
[MU2 desktop and close protocols](#resident-desktop-window-control-mu2).
Bit 4 enables [MU4 text transfers](mobius_clipboard.md) for eligible application
windows. The service rejects unknown bits.
The only pixel format is premultiplied ARGB8888. Titles are not transmitted in
the current fixed create payload, so `title_length` must be zero. Each session
has at most eight window records. The deployed drawable pool is **eight surfaces
globally**. The allocator reserves one first drawable for each of the four
session slots, including slots not connected yet. Extra windows may use only
the unreserved remainder: one isolated session can own five drawables, and each
other session can still open its first. Freed extra slots can be borrowed by
another session; accepted windows are never evicted to rebalance. Exhaustion
returns a resource failure. Window-record and drawable-pool limits remain
separate. The service has one 800×600 front buffer per drawable, one private
800×600 staging buffer per session and one 800×600 scanout buffer. These
thirteen buffers use 24,960,000 bytes of pixel storage in total. Smaller windows
use that bounded pool. Legacy copied tiles use
no shared mapping. The optional F29 upload mapping is connection-scoped and
never the accepted front buffer. No GPU queue, screen capture or cross-application
pixel readback is provided. The independent text clipboard uses two bounded
1 MiB buffers inside Interactium, one published and one for pending writes.

The Qt Widgets QPA uses zero flags and reserved fields. It requests shared
uploads at hello and retains copied tiles when the service advertises no
shared support. Its ordinary named connection binds to the kernel-reported
peer on both endpoints before hello. The client rechecks that peer around
each exchange. The native SDK maps one exact address by default. A client
may offer up to 64 consecutive placements in descending order, each one
64 KiB lower. QPA offers the top 16 placements to coexist with libraries
that reserve the end of the VM arena before Qt starts. Only a local address
refusal during grant mapping advances to another placement. The grant,
authorization, session and original deadline are shared across attempts.
No occupied range is replaced. A failed mapping closes the connection once
the placements are exhausted. Launcher admission remains mandatory. Drawing and window calls
share a five-second deadline across send and receive. An opted-in clipboard
operation shares a single twelve-second client deadline across all fragments
and expires at the service fifteen seconds after the shortcut is routed. A lost connection
is closed without retry. See the [Qt guest results](../work_log/06b4381e_qt_shared_interactium.md).
Legacy `display_client` and
`gfxdemo` keep their exclusive v1 path: a direct second display client remains
busy while the compositor owns scanout. This profile does not change legacy
display-v1 ABI or relabel its old single-surface evidence as multiwindow evidence.

## Frame and geometry rules

`begin_frame` requires the current window dimensions, a whole-pixel stride,
bounded bytes and a frame serial newer than the last accepted serial. There is
one pending frame per session. The service binds staging to the selected
window and resets the row markers for its current height.
Unsubmitted pixels retain their accepted values. A tile's complete bounds,
source offset, length and premultiplied channels are validated before any pixel
in that tile changes. Each channel must be no greater than alpha.

On the first partial write to a row, the service copies that row's current
window width from the front buffer. A first write covering the whole row
initializes it directly. Later tiles on the same row preserve earlier writes.
Commit copies only initialized rows back to the bound front buffer, using
the fixed surface stride. Reusing staging after cancellation, a window change
or disconnection follows the same initialization rules. Resize still erases
discarded pixels before they can become visible again.
The service loop processes at most one request from
each active session, one display input and one composition pass per iteration.
Shared upload snapshots are bounded to 64 KiB per request. Reclamation retries
perform one attempt per occupied upload slot per iteration, so a pinned retiring
grant does not spin or stop another admitted session from making progress.

`commit_frame` makes staging visible only after the full request validates.
`cancel_frame` discards staging without changing the front. A commit reply means
accepted, not vertical-blank presentation or persistence. Damage comes from the
actual accepted tile rectangles, including writes omitted from a client's dirty
hint. The compositor combines affected bounds and recomposes every intersecting
layer in z-order, then submits only that display rectangle. Premultiplied
source-over uses integer encoded-sRGB channels with `(channel * inverse + 127) /
255`; it does not claim linear-light colour management.

Configure permits position, positive size within 800×600 and `flag_visible`.
Unknown configure flags are rejected. Successful configure retires an in-flight
frame for that window: its later tiles or commit are stale and rejected. Resize
preserves only the intersection of the old and new sizes, initializes newly
exposed pixels to the profile background and clears discarded pixels. Shrinking
then expanding cannot reveal old, hidden pixel data. Old and new extents are
damaged; hiding, closing and owner loss also repair the uncovered area.

The old implementation acknowledged `close_request` without changing state.
It now performs an owner-authorized close: it destroys that client's window,
retires its pending frame and input, and returns an acknowledgement. A foreign
or stale token is denied. It does not terminate the process or grant authority
to close another application's window. Applications may instead use the existing
`destroy_window` operation. The stricter validation and effective close replace
undefined or false-success behaviour; no supported nonzero field is repurposed.

## Input ownership and failures

A real pointer press focuses and raises its hit-tested window. Explicit launch
provides one activation permission; afterward an application may request focus
only while the focused window already belongs to it. Background create/focus
cannot raise a new fullscreen window above another application's active window.
Keyboard presses and their
repeats remain assigned to the original press owner until release, including a
focus change. If that window disappears, its release is discarded. A held
pointer gesture is captured by its initial press window until every button is
released. Crossing another window does not deliver that gesture to it. Pointer
leave notifications carry no pressed buttons. Loss, hide or destruction of the
capture owner suppresses the remaining held gesture; a fresh press is needed
after release. Hidden windows receive no new hardware input.

Per-window monotonic input sequences, the bounded event queue and explicit
resync/loss reports remain in use. The 64-entry queue is shared, with 16 entries
reserved per admitted session under pressure. Idle reservations are borrowable:
a single session may still use all 64 entries. On a full queue, a session already
holding 16 entries replaces its own oldest evictable entry. A session below 16 reclaims an
entry from the session holding the largest backlog. Windows in one session share
that reservation; one application cannot erase another's reserved input with a
burst. Borrowed entries may be evicted, and their original window receives the
existing loss/resync indication. Synthetic resyncs use the same queue, preserve
carried loss if evicted, and do not count as an additional lost input event.

Hiding a window discards queued hardware input and pending loss reports; showing it
does not resurrect either. Closing the focused window selects the
topmost remaining visible window. Disconnect, fault, kill and successful exec
invalidate all of a peer's windows, input and staged frames. The next service
scan repairs their pixels without affecting another peer's accepted frame.

Malformed framing for which an authenticated response cannot be constructed
closes only that session. A synchronous caller observes the revoked transport
instead of waiting forever. Ordinary operation errors receive a typed status.
The SDK client serializes one transaction per instance through its caller; it
does not provide an internal cross-thread mutex. Its send and receive waits
share the caller's **original absolute monotonic deadline**. Timeout, malformed
reply, changed peer or transport loss closes the session. An uncertain mutation
is never retried automatically. A controller may create a new service and
explicitly rebuild a new session, without silently restoring old capabilities.

Display v1 and named IPC currently have no shared wait set. The production
service performs a bounded fair scan of each active client and the input source;
when no work progressed, it sleeps for 10 ms on the existing monotonic timer.
This is an explicit polling cadence, not an event-notification or zero-wakeup
claim. A slow client cannot hold the service in a client-specific blocking wait.

## Build and qualification

Use the matching ordinary SDK to compile
`scripts/build_mobius_multiwindow_probe.py`, then run
`tests/mobius_multiwindow_guest.py`. Its two applications have different PIDs and
different endpoint sessions. QEMU PS/2 events and actual scanout images cover
overlap, focus, partial frame visibility, cancel/commit, resize/move, ownership,
one application faulting while staging, service loss, fresh service recovery and
the retained exclusive display path. Source, SDK, image and tool identities are
bound by the runner; resource counters must return exactly to their baselines.

`tests/mobius_multiwindow_host.py` runs the existing Interactium model, transport
and demo regressions plus full-reference-versus-damage comparison and protocol
negative cases under ASan/UBSan. LeakSanitizer is separately labelled unavailable
on the current ptraced host; target resource return is measured independently.

The SDK manifest describes implementation, with qualification belonging to a
matching run. An optional independently rebuilt threading SDK can compile and
run the same protocol consumer with its own `crt0_posix.o`, matching threaded
newlib and `libxos.a`. That profile exercises a real pthread, separate TLS/errno,
and join before window creation; it does not qualify a C++ standard library or
concurrent calls on one client instance. Qt package rebuilds,
installed Mobius/ClarkE combinations, glass effects, physical GPU hardware, SMP
and long stress retain separate evidence requirements.

The matching P1-G ordinary and threading SDK qualification is recorded in the
[2026-11-28 report](../reports/p1_g_multiwindow_20261128/README.md). Its source,
runtime and image bindings delimit that result; it does not upgrade unrelated
SDK producer receipts or earlier single-surface evidence.

## Producer-local F20 resource observation

The serialized server loop may read [window-service resources](../../src/user/interactium/service.hpp)
and [admission resources](../../src/user/interactium/admission.hpp). Each accessor
returns bounded aggregate values without modifying the producer or reserving
capacity. The counters reflect the event loop's current state, including
any cleanup still awaiting its next sweep.

| Observation | Meaning |
|---|---|
| Desktop and application grants | Occupied role-specific rows and their limits. Attached grants include a bound peer awaiting hello or draining disconnect while its grant remains valid. |
| Sessions | Window-protocol sessions that completed hello, with the session table limit. |
| Windows | Active window records, the record-table limit and the per-session quota. Hidden windows still count. |
| Drawable surfaces | Occupied window front buffers and their pool limit. A service instance without a drawable pool has zero drawable capacity. |
| Input | Ring entries including queued resyncs, the ring limit, and accumulated input loss still awaiting a resync. Loss already represented in a queued resync falls outside the pending value. |

Pressure counters saturate and have the lifetime of their producer instance.
Grant counters record desktop or application quota rejection. The session
counter records an otherwise valid owner reaching a full session table. Window
and drawable counters distinguish the two admission checks. Invalid input,
duplicate owners and unauthorized requests fall outside these counters.
The input counter records entries evicted by a full ring, including evicted
resync entries. It counts queue pressure rather than unique lost input events.
Revocation, disconnect, and draining release current occupancy while preserving
the pressure counts.

The [authenticated desktop owner channel](desktop_admission.md#owner-resource-snapshot)
exposes the current grant, session, window, drawable and input counts through
its own resource operation. The accumulative pressure counters remain in the
service. The window protocol continues to expose each client's own state.

## Shared upload buffer (F29)

Hello bit0 opts into operations 15–17; a service without the required sys88
bulk-grant, local-release and delegation-consent features returns capability 0.
Existing zero-capability clients continue using copied tiles. An older service
may reject the opt-in hello; the SDK does not replay the connection or silently
change a requested profile. The ordinary and threading SDK manifests describe
the optional extension independently of matching guest qualification.

After hello, the client authorizes one grant from the already authenticated
service PID with exactly read/write mapping rights (3), then sends empty op15
with object 0. The service creates one zeroed 64 KiB grant for that session,
maps it read-only in its own address space, and delegates only rights 3 to the
peer. Success returns the 16-byte binding; errors return the existing ack/status.
The client finishes its own consent receipt, checks the exact returned handle,
and maps it at a caller-selected free VM arena address. Neither wire direction
contains a virtual/physical address. A second live binding is busy.

Op16 carries the 56-byte shared-tile payload. Its ordinary tile fields retain
all frame serial, geometry, stride, source offset, length and premultiplied-alpha
checks. The buffer token must match this session's binding; offset plus length
must fit 64 KiB without overflow. Each request snapshots at most 64 KiB once into
a service-private buffer, then validates and copies only that private snapshot
to staging. A concurrent client writer may race its own pixel contents, but
cannot alter already validated pixels, accepted fronts, another session's
buffer or an address used by the compositor. Accepted writes determine damage;
commit/cancel remain unchanged. This is shared upload, not zero-copy scanout.

The mapping is an explicitly **revocable connection-scoped upload object**.
The SDK serializes writes and exchanges, checks peer/deadline before writing,
and stops using the mapping after transport failure. Normal op17 teardown first
releases the client's holder locally, then sends the binding with bytes/reserved
zero. The service closes the managed grant, revoking any retained mappings and
reclaiming backing pages. Disconnect, controller revocation and service shutdown
also retire it. A stale token cannot select a later grant. Raw memory access after
connection revocation may fault; this API does not promise transparent recovery
or a durable shared allocation. A service fault/exit follows the existing kernel
holder cleanup; surviving client holders are released by SDK close or process
exit, and cannot access a replacement service's buffers.

If a grant is pinned, global close may return busy. The service retains that one
retiring object and its slot, stops reading it and retries once per event-loop
pass. Its owner cannot reconnect to allocate another upload while that object is
pending. Other reusable client slots continue making progress. Once the pin is
released, the old token can finish teardown and the slot becomes reusable.
Per-session maximum is one grant/16 backing pages; the service holds at most four
grant references and four read mappings, with one shared 64 KiB private snapshot.
Clients have no manage/delegate right and cannot revoke the service's mapping.

The SDK retains an unfinished consent ID or holder when local cleanup fails;
`recover_shared_buffer()` can retry before reopening. Destruction attempts
cleanup once, with process exit as the final kernel fallback. No cleanup path
queries or cancels another thread's process-wide consent.


## File offers and cursor messages

Wire v1 operation 18 starts a bounded file-reference drag from the
press-owning surface. Operations 19 and 21 cancel or inspect it. A release
selects the destination by hit test. Operation 20 takes its one pending
drop and returns the 3096-byte payload (up to 3072 bytes of references).
An undersized reply buffer leaves the drop pending. Operation 22 carries
the serial and signed completion result. Only the matching live target may
acknowledge it once. A reference conveys no file authority. The receiving
application resolves and validates it in its own Files session. Operation
24 selects a cursor using an eight-byte shape and reserved-zero payload.
These messages use the existing 48-byte header and endpoint identity.

## Resident desktop window control (MU2)

The v1 extension uses hello bit1 for desktop management and bit2 for
cancellable close events. A desktop grant, its issuer and its PID/image generation
come from the private admission table. A client-supplied window role, credential
field or hello bit cannot establish that grant. Existing zero-bit and shared-only
clients keep the previous wire behaviour. Unknown capability bits are rejected.
Only a live desktop ticket may receive bit1. The service clears bit1 for all
other peers and preserves independently negotiated bits. Ordinary clients can
opt in to bit2.

Operation 25 (application_windows) uses object 0 and a 16-byte payload of
application PID and image generation (two u64). Its successful 264-byte reply
is count and reserved-zero (u32), followed by up to eight 32-byte entries,
zero-filling unused slots. Each entry carries the live object (u64), x/y (i32),
width/height (u32), flags (u32) and reserved-zero (u32). Flags 1, 2, 4 and 8
mean visible, active, minimized by the shell, and accepting close, respectively.
Only normal windows of that application under the same issuer may be exposed.
The desktop learns the pair from the authenticated MU1 controller. No titles,
pixels or filesystem access are returned. Results are ordered by ascending
object ID and include client-hidden and shell-minimized normal windows.
A missing peer or mismatched identity
cannot resolve a window.

Operation 26 (manage_window) uses the target object and a 24-byte payload
containing the same PID/generation, a u32 action and reserved-zero u32. It
returns an ordinary signed status. Actions activate=1, minimize=2, restore=3
and request_close=4 must recheck both live grants, issuer, object owner and
generation at execution. A stale object or revoked grant is denied. The service
keeps shell minimization separate from a client's own hidden state. Activation
does not show a client-hidden window. Preserve press ownership and cancel
capture on hide. Surface data and process lifetime survive minimization.
Restore raises a still client-visible window. A close request requires the
target's bit2 consent and queues input kind 6 to that exact window. The GUI
receives a regular close event and may cancel it. A successful request does not
destroy a surface or terminate a process. No management command grants broader
input authority. Unsupported clients retain their own close controls.
An unnegotiated close returns -4. One outstanding close is retained per object
until polled or destroyed. A duplicate awaiting delivery returns -3. Hiding,
minimizing and hardware queue pressure preserve the queued notification.

While a live desktop has negotiated bit1, Alt+Tab cycles in ascending object
order through visible normal application windows under the same issuer,
wrapping at the end. Interactium consumes the selected Tab press, repeats
and release together. The original Alt owner receives its release. Without
an eligible target, ordinary keyboard routing applies.

Hello bit3 enables operation 27, `input_state`. The existing input operation
cannot tell an idle Qt popup that another process took focus. A client using
this extension polls its own window with an empty body and receives the
current focus flag (bit0), event-present flag (bit1), a reserved-zero u32 and
one input payload. A poll without an event returns a zeroed payload. Reject
foreign objects, short response buffers and missing negotiation before
dequeueing anything. The snapshot is taken on the service's input loop and
may already have changed when received. This represents current focus,
independent of the press owner of the dequeued input. Qt drops the popup
when it loses focus. No notification queue or extra polling thread is needed.
Old clients keep using operation 10.

# Mobius copied multiwindow profile

This profile uses the deployed Interactium user-space service and its existing
wire version 1. It allocates no syscall, display action, wire operation, or
reserved field. The final scanout remains one exclusive display-v1 client.
Applications have separate authenticated IPC sessions and private RAM; the
compositor receives copied pixels, never client virtual addresses.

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
Header flags and reserved fields are zero. Client capability requests are zero;
the only pixel format is premultiplied ARGB8888. Titles are not transmitted in
the current fixed create payload, so `title_length` must be zero. Each session
has at most eight window records. The deployed drawable pool is **eight surfaces
globally**, not eight surfaces for each client. Exhaustion returns a resource
failure without evicting existing surfaces. The service has two 800×600 buffers
per drawable surface and one 800×600 scanout buffer: 32,640,000 pixel-storage
bytes in total. Smaller windows use that bounded pool. No shared writable
mapping, GPU queue, screen capture, clipboard or cross-application readback is
provided.

Existing Qt QPA clients use zero flags/reserved fields, copied tiles and the same
operations, after explicit launcher admission. Legacy `display_client` and
`gfxdemo` keep their exclusive v1 path: a direct second display client remains
busy while the compositor owns scanout. This profile does not change legacy
display-v1 ABI or relabel its old single-surface evidence as multiwindow evidence.

## Frame and geometry rules

`begin_frame` requires the current window dimensions, a whole-pixel stride,
bounded bytes and a frame serial newer than the last accepted serial. There is
one pending frame per session. The service first copies its accepted private
front buffer to staging, so a submitted tile may update only part of a frame.
Unsubmitted pixels retain their accepted values. A tile's complete bounds,
source offset, length and premultiplied channels are validated before any pixel
in that tile changes. Each channel must be no greater than alpha.

The front/staging copies for begin and commit cover only the current window's
width and height, using the fixed surface stride. A small window does not copy
the unused portion of an 800×600 surface on every frame. Resize still erases
discarded pixels before they can become visible again; this does not change the
allocated surface pool or introduce a shared mapping.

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
after release. Hidden windows receive no new input.

Per-window monotonic input sequences, the bounded event queue and explicit
resync/loss reports remain in use. The 64-entry queue is shared, with 16 entries
reserved per admitted session under pressure. Idle reservations are borrowable:
a single session may still use all 64 entries. On a full queue, a session already
holding 16 entries replaces its own oldest entry. A session below 16 reclaims an
entry from the session holding the largest backlog. Windows in one session share
that reservation; one application cannot erase another's reserved input with a
burst. Borrowed entries may be evicted, and their original window receives the
existing loss/resync indication. Synthetic resyncs use the same queue, preserve
carried loss if evicted, and do not count as an additional lost input event.

Hiding a window discards its queued input and pending loss report; showing it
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
| Drawable surfaces | Occupied pixel-buffer pairs and their pool limit. A service instance without a drawable pool has zero drawable capacity. |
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

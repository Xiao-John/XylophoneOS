# Explicit desktop admission

Interactium's public name is discovery, not desktop authority. A successful
sys86 connect, an authenticated nonzero PID, an account login, a pathname or a
claimed window role does not grant a process a GUI session. Before using the
unchanged Interactium window protocol, a process image must have an explicit
grant from this compositor instance's private controller.

## Controller and application boundaries

The existing loader `spawn_options.prepare_child` callback runs after mapping
the image and before making the child runnable. The trusted owner uses that
callback to create two ordinary sys81 channels to its owned, building compositor
child. The kernel supplies each endpoint's direction, peer and controller PID.
The compositor admits only a unique pair whose peer and controller are its
actual parent; it verifies the parent's current image generation through sys90.
After the compositor is runnable, the owner sends initialize with that exact
identity and a monotonically increasing sequence. The kernel rejects IPC sent
to a building process, so the callback only establishes the channels; the service
waits for initialize before publishing its name. The owner checks the child peer and generation before accepting the
ready response. No service-name lookup establishes management authority.

The wire is a separate user-space protocol, defined by
`xos/interactium_control_abi.hpp`: version 1, a 56-byte request and a 32-byte
response for initialize, authorize, revoke, attach_launcher and detach_launcher.
The F20 owner resource operation below has its own success response. Unknown
operations, fields, duplicate sequence numbers and malformed framing fail
closed. Requests and responses have a five-second absolute monotonic deadline.
The controller performs no automatic replay.

The trusted controller validates each GUI target with sys90 as its own building
child, then records `(PID, image_generation)` before the loader starts that child.
A subsequent loader failure explicitly rolls back the grant. The compositor
trusts the authenticated controller's policy decision about its children; sys90
does not let the compositor observe arbitrary unrelated processes. A hostile
controller is therefore inside the trust boundary, not an unprivileged GUI app.

The original owner may explicitly attach **one non-GUI session launcher** using
another pair of sys81 channels. Both endpoints still name the original owner as
their controller. The launcher adopts only this unique kernel-authenticated pair
and verifies the live compositor peer. It may authorize its own building GUI
children, but may not attach further launchers. GUI children receive only an
admission record; they receive no management channel or child-spawn authority.
The admission record is not a transferable bearer token.

An owner can have two compositor control endpoints, two delegated launcher
endpoints and two other extended endpoints within the existing six-endpoint
sys81 owner limit. This uses the existing `create_extended` mechanism and does
not increase its budget. A terminal plus launcher configuration and the Pumpkin
login path require their own matching guest checks; host mocks do not prove
these combined kernel budgets or startup timing.

`spawn_options.extended_control_channels` explicitly selects that existing mode
for a dynamic image's READY/ACK pair after the desktop callback. Ordinary dynamic
launch defaults remain at four. The field carries no child terminal metadata and
does not invent a terminal handle; actual terminal startup retains its existing
independent selection. This parent-side SDK option changes no startup wire layout.
Existing xsh restrictions while a terminal session is active remain in force.

## Revocation and image replacement

The compositor checks both directions and the controller's image generation
before processing each control request. Losing the owner pair, owner exit or
generation change closes all client sessions, destroys windows and pending
frames, purges queued input and revokes all pending admissions. Losing only the
delegated launcher revokes that launcher's grants and windows. The outer owner
and separately issued grants remain usable. A launcher that never initializes
is retired after five seconds. Controller backpressure is bounded by the same
deadline. Logout closes the control scope before its owned child processes are
reaped; login creates a fresh scope and ticket sequence.

Two existing kernel mechanisms have different responsibilities:

* Successful exec unconditionally revokes the old image's **sys84–86** endpoints,
  pending accepts and published names. Existing GUI sessions therefore cannot
  survive exec; the new image generation cannot use the old admission to reconnect.
* **Sys81** has an explicit quiescent-channel preservation mechanism. Even if a
  controller deliberately preserves these channels across exec, its new image
  generation fails the old control handshake. A private handle alone cannot
  continue an old management session.

The controller prunes ended or replaced children before another launch so bounded
admission records can be reused. This bookkeeping is not the security check for
an already connected client: the kernel's exec revocation applies immediately.
PID values are not hardcoded, and a later process or login cannot reuse a stale
grant, window token, sequence or pending input queue.

## Connection and input limits

The service retains four client slots: one reserved desktop admission and three
application admissions. Each exact PID/image may attach at most one channel.
The service queries both endpoint peers and observes the connected peer's image
generation before binding a slot. Ungranted peers are closed without occupying
one. It drains a pending name connection even when all slots are active, and
polls private control independently before client work.

An admitted channel must complete hello within two seconds of acceptance.
Duplicate connections from the same process do not consume additional slots.
Handshake expiry, peer closure, malformed framing and permission revocation
release the transport and all session state. A completed session has no idle
hello timer; its disconnect reply has a separate two-second drain deadline.
Expired or revoked slots are reclaimed before accepting a replacement or routing
hardware input. The general sys86 pending queue and system endpoint budgets still
exist; this is bounded desktop admission, not a claim of scheduler or global IPC
fairness against unlimited hostile traffic.

An explicit GUI launch supplies one activation permission. The first connection
takes it and its first created window uses it; reconnecting cannot refresh it. A focused
application may activate another of its own windows. A background application's
focus request is denied, and newly created background windows are placed below
the existing windows, so creating a fullscreen surface does not steal the active
window or keyboard focus. A genuine Display pointer press can raise its hit-tested
window. Existing press-owner, pointer-capture and focus fallback rules remain.
The controller's explicit launch selection and hardware pointer input are trusted;
this does not authenticate the pixels drawn by an application the user chose to
run, nor implement a secure-attention/login-screen protocol.

## Supported launch entries

At `xsh>`:

```text
interactium-start
interactium-run /usr/bin/mobius.elf
interactium-run --background /bin/notes.elf /note.txt
interactium-session /usr/bin/mobius-session.elf
```

`interactium-start existing-display` creates a fresh private compositor scope
while retaining an already explicitly granted Display service. Plain
`spawn interactiumd` lacks the initialization pair and fails closed.

`interactium-run` grants GUI admission to exactly the new image. It grants no
management channel or spawn delegation. `interactium-session` explicitly trusts
a non-GUI launcher, grants the existing bounded child-spawn authority and attaches
its private control pair. Aurora's session program and the SSG session supervisors
use that entry, authorize their GUI children in `prepare_child`, and keep their
ordinary consumer/subscriber children outside the GUI control scope.

Pumpkin uses the same owner/controller mechanism for the verified compositor
and verified Mobius image after the existing authentication/resource checks.
Closing or revoking the managed login tears down that scope. This does not make
every authenticated account process a trusted launcher.

Ordinary `exec`, `exec-file`, `spawn-file`, `exec-driver`, bare commands and Dash
remain ordinary execution. `dash -c /usr/bin/mobius.elf` intentionally fails GUI
admission: the shell has not been granted or implemented this controller protocol.
Guest recipes use the explicit entries for positive GUI checks and retain ordinary
Dash/exec as refusal controls. They do not turn all normal exec into GUI admission.

## Validation scope

`python3 tests/interactium_admission_host.py --output build/desktop_admission_host`
executes the production admission table, client gate, window policy and controller
server on host, alongside existing transport/model/multiwindow/demo regressions,
in ordinary and ASan/UBSan modes. The controller fixture models sys81/sys90 access
rules; it does not replace kernel execution. It includes preserved-control-channel
exec rejection, launch rollback, issuer isolation, exact hello deadline, controller
sequence replay, output backpressure and launcher initialization expiry.

`python3 tests/interactium_guest.py --image build/desktop_system/xos-install.iso`
checks the actual built-in clients, ordinary refusal, four prehello connections
from both ungranted and admitted processes, concurrent legal launch, deadline
reclamation and resource return. The existing Mobius multiwindow, Qt and Pumpkin
guest runners use the explicit entries and retain their pixel, input, logout and
relogin assertions. Host PASS is not a claim these guest commands have run on the
new source; only their matching system/report bindings establish that qualification.


## Owner resource snapshot

Operation 6 `resource_snapshot` uses the authenticated original owner pair
described above. The request sets only version, size, operation and sequence.
The service verifies the peer, controller, current owner image generation and
request sequence before it samples. A delegated launcher receives a 32-byte
`process_error_denied` response. A GUI client lacks this control pair.

Success is the registered 96-byte response. It contains one monotonic sample
timestamp and the used/capacity pairs for all grants, attached grants,
established sessions, window records, drawable surfaces and queued inputs.
Both grant counts use the admission-table capacity. Attached grants precede
hello and remain subject to revocation. The read reports the values currently
held by the event loop, which can include cleanup awaiting a later loop
iteration.

The new owner requests a 96-byte capacity for its response channel. All legacy
operations still return 32 bytes, including on that larger channel. A legacy
service rejects the new operation with its 32-byte `process_error_invalid`
response. This response leaves the controller available for legacy operations.
An absent provider is reported as `process_error_state`, distinct from
successful zero occupancy and an adopted launcher's `process_error_denied`.
The owner verifies the reply and live image generation within the original
deadline before publishing a snapshot. Errors leave the caller's previous
output intact. A malformed or expired reply closes the control pair.

Xsh exposes the same read as `interactium-resources` while it owns the running
desktop. The command prints one current sample and the named used/capacity
pairs, or reports the query's error code. See the
[ABI registration](abi_registry.md#f20-服务端资源观测认领2026-12-01).

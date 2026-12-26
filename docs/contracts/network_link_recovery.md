# Network recovery after a link transition (P1-I2 / F28)

The existing user-space VirtIO-net service now observes the negotiated VirtIO
network link status. A link transition retires the old DHCP application epoch
and starts a new bounded acquisition after link-up. It does not recover an old
TCP connection or turn a stale device grant into authority over another device.

## Driver signal and compatibility

When the modern VirtIO network device offers `VIRTIO_NET_F_STATUS` (bit 16),
the driver negotiates it and reads the little-endian device status field at
offset 6 of the device configuration. The link is up only when bit 0 is set.
It retries a bounded number of reads around the common configuration generation
to avoid accepting an inconsistent configuration sample. An unstable sample is
unavailable and causes the service to fail closed. The generic device grant
must still belong to the process before any status read.

A device without the status feature retains VirtIO's compatibility behavior:
the link is treated as up. Such a device cannot qualify automatic link-loss
detection through this interface. This interpretation follows the official
[VirtIO 1.2 network-device specification](https://docs.oasis-open.org/virtio/virtio/v1.2/virtio-v1.2.html).
The driver signal adds no public syscall or MMIO grant right. The static F28
profile exposes its recovery state through the read-only Net2 operation below.

## Loss and re-acquisition

The service checks link state before normal input and timer processing. On loss,
it closes the application traffic gate, invalidates the published lease with
the existing `link_lost` reason, retires all application sessions and their
connection/ticket generations, clears DNS state and both configured resolvers,
stops DHCP, and removes the interface's old ARP and transport state. Queued RX
frames are drained without application delivery while the link is down.
Transmit checks the driver link status as well as the stack gate.

Time spent with the link down does not consume a new acquisition budget or
continue DHCP retry traffic. A subsequent up transition drains retained input
before starting a fresh DHCP transaction and acquisition clock. The new lease
still passes the sealed server/address/router/resolver policy and address
conflict detection before its tuple is published. It receives a new application
epoch even if the same address happens to be offered. An initial down link
follows this same path and has no static-address fallback.

Old UDP payloads queued behind unresolved ARP, pending TCP SYNs, existing
connection handles, resolver subscriptions and cached answers cannot become
valid again after re-acquisition. An unsolicited late ARP answer may update
new-epoch neighbor state under the ordinary stack rules; it cannot restore
the retired old packet queue. Applications must authenticate a current session
and open new connections. DNS success still grants no egress authority.

## Static IPv4/IPv6 recovery (F28)

The fixed dual-stack profile keeps the service and controller alive across a
link loss. It retires every application session, connection, DNS subscription,
ARP/ND queue and old IPv4/IPv6 address state before publishing `down`. It drains
retained input and allows no application traffic while down. Link-up publishes
`probing` and runs fresh IPv4 ACD plus IPv6 link-local/ULA DAD. Only address
control traffic can leave the interface during probing. Successful checks
restore the installed IPv4 tuple and publish `ready` in a new epoch. A detected
address conflict publishes `conflict`, keeps the application gate closed, and
requires another link transition before a new attempt.

New sessions may observe recovery while probing; OPEN returns `would_block`.
Publishing `ready` retires those sessions too, so applications authenticate a
fresh session and explicitly open new connections. Old handles, queued UDP,
pending TCP SYNs and old snapshots never regain validity. No application
request or payload is automatically replayed.

Net2 operation **22** `link_status` accepts no object, flags, transport, address,
port or payload. It returns a 32-byte `link_snapshot`: `u32 revision=1`, `u32
state` (`down=0`, `probing=1`, `ready=2`, `conflict=3`), `u64 epoch`, `u64
changed_at` (monotonic nanoseconds), `u32 conflicts`, `u32 reserved=0`. Epochs
increase on each published transition and do not wrap. The existing installed
configuration remains a configuration record, not proof the link is ready.
The native clients validate the exact snapshot and preserve output on error.
Old servers and the DHCP profile return `unsupported`; clients explicitly
probe this operation, and DHCP callers retain `lease_status` operation 18.
Existing capability flags/revisions and operation layouts do not change.

### Retained readiness pages

A retired session's read-only readiness page is marked permanently invalid
but remains safely mapped until its client releases it. The service keeps its
owner handle, mapping and original inherited-domain charge. Reconnecting,
forking into a narrower domain, or cycling the physical link does not erase
that charge. Each ancestor domain permits at most four active plus retired
pages, within the twelve-page service pool; unbudgeted peers share the same
conservative group. Other roots retain their separate allowance.

The service uses sys88 `grant_reference_snapshot` only to observe references.
It releases an old page only when there is exactly its own handle and its own
mapping, and then only after actual `grant_release` succeeds. Extra mappings,
unknown results and busy release retain the page and quota. It does not revoke
a client mapping asynchronously while libc may be reading it. Kernels without
the new query disable optional readiness pages and keep the bounded RPC path.

## Device disappearance is a separate boundary

The current sys89 configuration query returns the snapshot sealed when a
device grant was created. It is not a live PCI presence or device-generation
query. A live process must not infer hotplug identity from an old BAR mapping,
an all-ones MMIO value, or a cached PCI tuple. This module does not introduce a
PCI hotplug manager, firmware resource allocator or generic presence event ABI.

A controlled replacement must first stop and wait for the old service so that
the driver resets queues and releases DMA/MMIO authority. After an actual PCI
device removal and insertion, the controller must obtain a new grant from the
current device identity and launch a new service; that service must perform new
DHCP and ACD. A QMP `set_link` operation alone proves neither device removal nor
device reappearance. The generic PCI reset observer is retired on grant disable,
after DMA-stop observation. Its mapping is unmapped and its bounded slot becomes
available for a fresh inspection. A new grant at the same BDF must map the new
function's current BAR, never reuse the former observer. Failed unmap leaves
that slot occupied and prevents admission; a rejected mapping never publishes
an observer. This changes no public device grant right or wire format.

The controlled QEMU fixture preserves the guest's unacknowledged ACPI eject
request as a separate observation. It may then force `realized=false` through
QOM and must observe actual removal through `query-pci` before `device_add`.
An unconfigured replacement must fail closed. To test the service recovery
boundary independently of the absent guest PCI allocator, the host fixture
may pause vCPUs and use QEMU's documented [qtest PIO protocol](https://www.qemu.org/docs/master/devel/testing/qtest.html)
to assign the old, now-unused exclusive BAR ranges and IRQ to the **new**
function. Decode and bus mastering stay disabled until the new grant lifecycle
enables them. These are PCI configuration accesses, not reads of old MMIO.
The report distinguishes this host preparation from OS firmware/resource
configuration or ACPI eject support.

Unexpected device disappearance and automatic rebinding remain unsupported
without the missing generic identity/presence and PCI resource mechanisms.
Physical NIC qualification requires separate hardware evidence and is not
inferred from VirtIO or host tests.

## Qualification and rollback

The production DHCP/lwIP host suite exercises an initially down link, prolonged
down time, invalidation, a new address, fresh ACD, and retirement of queued UDP
and TCP work. Existing VirtIO queue tests and ordinary stack/service scenarios
remain separate regressions.

The static production stack fixture also exercises real ACD/DAD packets,
old-epoch retirement, late ARP replies, fresh UDP progress and conflict denial.
The readiness-pool fixture executes the production retention policy against
explicit holder/mapping/release outcomes. These host tests are not guest
qualification; the stage guest records real endpoint, grant and driver behavior.

`tests/net_link_guest.py` binds a freshly built system, its native SDK and caller,
the sealed `link_profile.json`, serial output and Ethernet capture. Its QMP link
transition is observed by the actual driver; independent DHCP/ARP peers verify
new transactions, ACD probes and application nonces. The probe holds old UDP and
TCP behind real unresolved ARP before loss, then injects the late ARP answer
after a new lease. The runner separately tests unconfigured replacement denial
and controlled `device_del`/QOM removal/`device_add`, with explicit host PCI
preparation after service stop. An old caller remains alive until the new
service appears and must reject its identity. A new DHCP transaction, fresh ACD,
a fresh application nonce and exact resource recovery are required. Defined
tests are not pass evidence; the corresponding report records the actual
outcome and hardware boundary.

Rollback selects the previous matching image and SDK. The installation policy
schema, ordinary Net2 clients and prior single-resolver profiles are unchanged.

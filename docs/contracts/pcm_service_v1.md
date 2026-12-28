# PCM output service v1

F29 adds `xos-pcm`, a user-space fixed-format PCM service using the
[Virtio sound output driver](virtio_sound_output_v1.md). The existing
`xos-audio` PC Speaker protocol remains independently available. No syscall or
kernel audio policy is added.

## Authority and lifetime

The supervisor creates a protected child, grants only QUERY/MMIO/DMA rights for
an explicitly selected device instance, and sends the token on a private
bootstrap channel. The service authenticates that channel's kernel-recorded
controller. Device paths, service names and client-provided PIDs confer no
authority. `pcm-start <instance>` selects the device; QEMU's test profile assigns
the sound device PCI 07.0, instance 57.

The SDK requires the expected service PID and authenticates both connected
endpoints. The service authenticates both endpoints' PID, image generation and
complete inherited process-budget identity. It admits four ordinary application
sessions globally, one per PID, but at most three may share any ancestor budget
domain; all unbudgeted peers share one conservative bucket. This leaves capacity
for an independently launched application. A fifth slot remains reserved for
the bootstrap controller and is exempt from application-domain quotas. Only
that controller can stop the service; it has no sample ring and cannot write
audio. Each admission receives a fresh, non-wrapping generation; late
completions from an exited client cannot update a replacement client's counters.

A newly admitted peer must complete its generation-binding information request
within 500 ms. A bound session with no structurally valid authenticated request
for 60 seconds is detached, releasing its ring and admission charge. Ordinary
SDK clients send the binding request as part of `connect`; continuing writers
and status/drain pollers refresh the idle lease.

## Fixed wire ABI

`pcm_service_abi.hpp` is the layout authority. Version is 1. Every message has a
64-byte header and at most 3,840 payload bytes. `revision`, `action`, `sequence`,
`deadline`, `object`, `result`, `frames`, `rate`, `channel_count`, `format`,
`flags`, `reserved` use fixed-width little-endian fields. Flags and reserved are
zero. Sequences are strictly increasing and nonzero within a connection.

Requests carry a monotonic absolute deadline, no more than 30 seconds in the
future. Information with object zero binds the admission generation. All later
requests carry that generation. A malformed frame closes the connection;
well-formed expired, unsupported or unauthorized requests receive an error.
Replies retain action and sequence, return the generation in object and clear
deadline and format fields. Information/status replies use `frames` as the
**72-byte snapshot payload length**, while write requests use it as a sample
frame count. Other replies have no payload and set frames to zero.

| Operation | Value | Result |
|---|---:|---|
| information | 1 | Bind generation; return snapshot |
| write | 2 | Accepted whole frames; partial progress is explicit |
| status | 3 | Current per-client accounting and application session count |
| drain | 4 | Success once all accepted, uncancelled frames are device-consumed; otherwise would_block |
| cancel | 5 | Discard this client's queued, unsubmitted frames |
| close | 6 | Cancel queued data and close after delivering the reply |
| stop | 7 | Controller only; stop admission and reset/close the device |

Frozen errors are invalid=-301, denied=-302, resources=-303,
would_block=-304, timeout=-305, closed=-306, io=-307 and unsupported=-308.
Admission failure closes the unadmitted channel. The native SDK exposes it as
a connection failure, without a fabricated per-session response.

## Bounded buffering and mixing

The only accepted format is 48,000 Hz, stereo, signed 16-bit little-endian PCM.
Each ordinary client owns a 2,048-frame ring (8 KiB); application rings total
32 KiB. One write carries at most 960 frames. When its ring is full, a client
gets would_block and cannot consume another client's reserved capacity.

The service processes clients in round-robin order, with at most one reply
pending per connection. In one turn it can retire a consumed reply, receive
one request and try one nonblocking send. An unread reply prevents another
request on the same connection. A full send slot preserves the prepared
reply for the next turn. A client that does not consume its reply is detached
after at most 500 ms or its earlier original request deadline. A request
that was already expired on receipt gets a timeout reply with the 500 ms
retention limit. The handshake and idle leases independently reclaim clients
that never request or stop requesting work. Mixing uses signed accumulation
and saturation to the 16-bit range. An active stream with insufficient frames
contributes zeroes. Its underrun counter increments once per affected period.
The hardware queue has two 480-frame periods in 32 KiB of pinned DMA.
No resampling, capture or unbounded buffering is implemented.

Accepted, submitted, consumed and cancelled counters have different meanings.
Only actual device consumption advances consumed. Cancel/close removes queued
frames; samples already in the two device periods may still play. A failed
device ends all sessions instead of reporting those samples as consumed. The
SDK does not replay uncertain writes after timeouts, lost replies or service
restart. Applications must explicitly connect to the new expected service PID.

An application exit releases only its session/ring. A service stop resets the
device before grant close; the kernel independently confirms safe DMA release
or retains quarantine. The shell's stop wait is bounded by the original
controller deadline. A lost stop reply never becomes an automatic restart.

## SDK and use

`xos/pcm_client.hpp` provides connect, write, status, drain, cancel, close and
stop. A client instance is used serially. Native and threading SDK manifests
publish the same fixed format, capacities and operation numbers through
`scripts/pcm_manifest.py`. `pcm-info` queries the reserved controller slot;
`pcm-play [ms]` runs a finite self-generated waveform probe (maximum 5 seconds).

## Focused evidence

The production mixer/session host test covers admission, independent capacity,
partial writes, saturating stereo mixing, silence, generation reuse, drain,
cancel and controller authority under ASan/UBSan. The production driver has its
own MMIO/DMA fixture and strict freestanding compilation.

`tests/pcm_service_guest.py` uses a real QEMU Virtio sound device and WAV backend.
It exercises four independently launched concurrent applications, rejects a
fifth while preserving controller access, kills one client while three finish,
then stops/reopens the device and plays again. It checks the captured sample
bytes and format. QEMU can leave streaming RIFF/data length fields zero; the
runner preserves the original file and separately writes a finalized container
around the unchanged payload. The report records both hashes. This is finite
emulator evidence, not physical hardware, recording or long-duration
qualification.

The [driver manager work log](../work_log/8b64dd81_driver_inventory_m2.md#pcm-并发写入诊断与修正)
records the concurrent writer and short reply deadline measurements.

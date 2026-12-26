# Virtio sound output v1

F29 provides a user-space modern Virtio sound output driver. The driver uses
existing device grants, MMIO mappings and pinned DMA; the kernel only authorizes
the device and observes reset for safe reclamation. PCI admission is the strict
`1af4:1059`, class `04:01` entry in `device_authorization_v1.md`.

Build a controlled QEMU sound image with `--trusted-dma-without-remapping`.
The default image denies PCI DMA; the VT-d NVMe profile does not admit Virtio.
See [DMA isolation](dma_isolation.md) for the trusted-device boundary.

## Supported device and stream

The driver implements the [Virtio 1.3 sound device protocol](https://docs.oasis-open.org/virtio/virtio/v1.3/virtio-v1.3.html#x1-53400014).
It requires modern PCI capabilities and `VIRTIO_F_VERSION_1`. It queries output
stream zero and requires 48,000 Hz, two channels and signed 16-bit little-endian
samples. Unsupported formats, directions or capability layouts fail before
playback. Recording, resampling, channel maps, jacks and optional sound features
are outside this fixed-format output interface.

Four split queues contain eight descriptors each. The event queue is populated
even though no optional event feature is negotiated. A single 32 KiB pinned DMA
allocation contains queues, bounded control messages and two PCM periods. Each
period is 480 frames (1,920 bytes, 10 ms); at most two are in flight. The driver
copies caller frames before publishing descriptors, so the caller can reuse its
buffer after `submit` returns. A third outstanding period returns `busy`.

## Completion and failure

`submitted_frames` counts published PCM frames. `consumed_frames` advances only
after valid device consumption completions. Out-of-order completions are held
until the contiguous prefix completes. Used-ring advancement, descriptor IDs,
lengths, duplicate completions and device status are checked before buffers are
reused. Event buffers are validated as a batch before being returned to the
device. Control requests have a one-second monotonic deadline.

`drain` preserves the caller's absolute deadline. Timeout does not imply the
device stopped or consumed the submitted data. A device error invalidates the
driver, attempts status reset, and closes its grant. The kernel independently
decides whether DMA may be reclaimed; unconfirmed reset leaves the device and
DMA quarantined. No completion or successful reclamation is invented. A normal
`close` resets the device before closing the grant.

## Evidence boundary

`tests/virtio_sound_host.py` links the production driver to a device-side
MMIO/DMA model. Its sanitizer run covers discovery, fixed-format negotiation,
DMA bytes, two-period backpressure, out-of-order consumption, malformed device
responses, bounded control timeout, reset refusal and device loss. The native
transport is also compiled as freestanding C++ with strict warnings. These
checks establish driver behavior; the PCM service module separately records
real QEMU playback and multi-client evidence.

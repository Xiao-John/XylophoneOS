# F29 Virtio sound output driver

## Scope and result

Implemented a modern user-space Virtio sound output driver using the existing
device capability boundary. It negotiates actual stream capabilities and fixed
48 kHz stereo S16LE output, publishes four split queues with a populated event
queue, and bounds output to two 480-frame DMA periods. Device completion is
separate from submission and safe across out-of-order completion.

Malformed completions and device loss fail closed. Control requests and drain
are deadline bounded; reset precedes grant close, with uncertain DMA lifetime
left to the existing kernel quarantine mechanism. No new syscall or kernel
audio protocol was introduced. See `docs/contracts/virtio_sound_output_v1.md`.

## Validation

- Production driver + device-side fixture under ASan/UBSan:
  `python3 tests/virtio_sound_host.py --output <external-dir> --sanitize`.
  Result: `VIRTIO_SOUND_HOST_PASS assertions=4605`.
- Strict freestanding host compilation of both driver and native transport
  passed (`-Wall -Wextra -Werror`, driver also `-Wconversion -Wshadow`).
- QEMU 11.1.3 was checked to expose the modern `virtio-sound-pci` device;
  this module does not claim guest audio playback. Service, SDK, bounded mixing
  and real playback are a separate immediately following F29 module.

## Review boundaries

Depends on the sound device admission module. Does not alter `docs/state.md` or
the legacy PC Speaker service. No unbounded queue, format conversion or capture
path was added.

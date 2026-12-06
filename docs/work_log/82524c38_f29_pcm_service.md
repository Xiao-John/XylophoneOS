# F29 bounded multi-client PCM service and real playback

## Changes

Added the `xos-pcm` service, production mixer, native client SDK, frozen v1 ABI,
shared native/threading manifest metadata and explicit supervisor controls.
Four authenticated application sessions each own a 2,048-frame ring; the
bootstrap controller has a separate reserved slot. Output is fixed 48 kHz
stereo S16LE. Partial writes, backpressure, consumed-vs-submitted accounting,
silence, saturating mixing and cancellation are explicit.

Only user-space code handles PCM and device queues. Device authorization and
DMA reset/quarantine use existing primitives. See `pcm_service_v1.md` and the
separate Virtio sound driver module. Builds can use a marked external output
directory; existing unrelated directories/source ancestors are rejected and
external clean requires the matching marker, preserving workspace disk limits.

## Focused validation

- `python3 tests/pcm_core_host.py`: production core passed ASan/UBSan for
  admission/isolation, clipping, silence, drain/cancel, generation reuse and
  controller authority.
- Locked GCC 16.2.0/Binutils 2.47.20260726/NASM 3.02 full system image built
  with `--quiet-demos-on-launch` and external output (65 MiB).
- QEMU 11.1.3 actual `virtio-sound-pci` output: 4 applications admitted, fifth
  rejected, controller remains available; killing one preserves the other
  three clients, which each drain 240,000 real sample frames and release their
  sessions. Device stop returns result=0; a fresh service resets/reopens the
  same device and drains another 7,680 frames.
- Captured 429,600 stereo frames, peak 12,000, including silence. Raw capture
  SHA256 `a0fd195bed3ef4e65e33f61ed8b9e1a1e082db59d624dc2d70d05fd0269dd312`.
  The guest scenarios passed before the initial standard-library WAV reader
  rejected QEMU's zero streaming chunk lengths. The corrected strict reader
  rechecked the unchanged capture offline; no guest execution was repeated
  just to rewrite metadata. Both raw and finalized-container hashes are in the
  external report. The raw PCM payload was never changed.

The image includes the independent authenticated peer-budget kernel module
being developed in parallel; PCM uses only the pre-existing endpoint peer
operation and has no dependency on the new budget query. A final combined
desktop/background-compiler run is recorded separately. No broad stress suite,
physical sound hardware or capture support is claimed. `docs/state.md` is
unchanged.

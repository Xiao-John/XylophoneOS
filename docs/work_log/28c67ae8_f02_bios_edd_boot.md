# F02 BIOS EDD kernel boot independent of optical media

2026-11-29. Depends on F01 firmware-map canonicalization. Original #469 and F01
evidence keeps its source/artifact identity.

## Delivered behavior

The ordinary build now emits an MBR stage and EDD disk loader. Shared BIOS code
owns the existing normalized memory map, ELF PT_LOAD admission and page-table
permissions. Transport-specific readers select ISO/ATAPI or BIOS EDD without
moving firmware interfaces into the kernel. A versioned source header records
u64 disk dimensions and linked kernel layout; malformed headers, capacity
overflow, source overlap and invalid ELF stop before kernel entry.

`make_boot_disk.py` builds a manifest-bound image with bounded copying and atomic
publication. `run_qemu.py --disk-boot` boots it with no optical drive, including
explicit ATA, modern Virtio and transitional-modern firmware paths. The 446-byte
MBR code boundary reserves the standard partition table for F03.

## Actual component evidence

The kernel used for this transport run is the **unchanged F01 ordinary kernel**,
build `8670d82667bcfbcc`, SHA-256
`df5f2521e290f637a90472cc6049f49377e5fcf165eee23668801f8e4ca0c634`.
The new loader stages were assembled with the same linked `kernel_layout.inc`;
the explicit overlay manifest records every actual loader source and the original
system manifest hash. This is not represented as a full F02 kernel rebuild.

- NASM 3.02 assembled both disk stages and the shared optical wrapper with the
  normal fatal-warning options.
- `python3 tests/boot_disk_host.py` passed four host tests covering complete
  header/range validation, u64 offsets, a 40 MiB streamed copy below 4 MiB peak
  traced allocation, exact extents and failed publication preserving the output.
- `python3 tests/boot_disk_guest.py --system ${SYSTEM} --output ${OUTPUT} --payload ${HELLO_ELF}`
  passed 12 real guest checks: no-optical boot, a 40 MiB+333-byte payload with
  exact RAM hash, kernel rodata R/NX, all three firmware disk transports, seven
  semantically malformed headers with valid recomputed checksums, and W|X ELF
  rejection. Every rejected case stopped before kernel entry.
- Public component evidence is `docs/reports/f02_bios_edd_20261129/`.

## Limits and next integration

F03 adds a single-disk Files partition and expands file-source lengths/readers.
The optional payload in this profile still resides in RAM. The ET_EXEC kernel
is still linked at 1 MiB; UEFI and relocatable kernels remain separate targets.
No ECS instance or physical machine has been booted in this run. The ordinary
full build and optical regression on the combined source remain the integration
gate before merge; old system evidence is not relabeled as that result.

## Additional ordinary-system regression

The public F02 source at `28ffcbca` was independently rebuilt without test
supervisor/capacity flags. Build `7d35d57b36b1e13c` passed the unchanged
`tests/iso_file_kernel_smoke.py` kernel-from-file and Files-service checks.
Exact build output, raw serial/QEMU logs, a labeled system-manifest field extract and source binding
are frozen separately in `docs/reports/f02_ordinary_20261129/`.
The test accessed its expected default paths via build-only symlinks into the
isolated ordinary output directory; no production or test source was changed.
This regression qualifies the shared loader's optical compatibility after the
F02 refactor. It does not replace the separately recorded EDD payload and
rejection-path evidence or add an ECS/UEFI claim.

## Image publisher identity race correction

A final host review found that recapturing a source digest after manifest
admission could accept a changed input. The publisher now snapshots the raw
manifest once, derives header kernel size and all boot/kernel copy identities
from that snapshot, and checks the captured manifest hash again immediately
before atomic image replacement. Optional payload copies retain their first
captured size/hash. The image receipt uses captured component identities and
the completed temporary image hash rather than reopening mutable input paths.

Seven host tests passed, including deterministic artifact-after-admission,
manifest-before-publication and payload-after-capture mutations. Every rejected
case preserves the prior output and removes its temporary file. Evidence is
`docs/reports/f02_image_identity_20261129/`. This host-only correction changes no
loader/kernel bytes; the earlier guest qualifications retain their exact
recorded source/artifact identities and are not relabeled as new guest runs.

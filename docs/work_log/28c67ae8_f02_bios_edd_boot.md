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

# BIOS disk boot and the XOSBOOT1 source contract

The `bios_edd_xosboot1` profile boots an ordinary disk through the firmware's EDD
interface. It does not require an optical drive, a secondary-master ATAPI port,
an ATA-only firmware path or a whole-kernel staging buffer. All firmware calls
remain in `src/boot/x86/`; the kernel receives the same normalized boot-info and
memory-region contract as optical boot.

## Source layout

| Byte range | Meaning |
| --- | --- |
| 0–445 | MBR bootstrap code |
| 446–509 | Ordinary four-entry MBR partition table; the builder leaves it empty until a data partition is requested |
| 510–511 | MBR signature |
| 512–1023 | XOSBOOT1 header |
| 2048–18431 | Bounded 16 KiB loader slot |
| At or above 18432, aligned to 2048 | Independently linked kernel ELF source |
| At or after the complete rounded kernel source | Optional opaque installation payload |

All integers are little endian. The 512-byte header has `XOSBOOT1` at byte 0,
u32 version 1 and header size at bytes 8 and 12, then five u64 fields at byte 16:
image bytes, kernel offset, kernel bytes, payload offset and payload bytes.
Bytes 56–63 are reserved. Five u64 kernel-layout values at byte 64 name the
linked start, end, rodata start, data start and bootstrap tables. Bytes 104–119
are reserved. The u32 at byte 120 makes the sum of all 128 header words zero;
remaining bytes are reserved and zero. This checksum detects accidental header
corruption; it is not authentication or verified boot.

Source offsets and container length use u64. The current compatibility kernel
has its existing ET_EXEC 1 MiB entry and below-1-GiB end, with a below-4-GiB RAM
module. In the first disk profile, an individual file remains at most
`0xfffff800` bytes; later source-reader expansion is a separate module. The
loader verifies its compiled layout against the source header and still checks
every PT_LOAD, file range, memory range, alignment, entry, overlap and W^X rule
before loading segment bytes. The header does not override kernel placement.

## Firmware transport and failures

The MBR checks EDD extensions and loads exactly the bounded stage slot. The
loader queries the selected boot drive's actual sector size and capacity; only
512-byte logical sectors are admitted. Every read uses a 64-bit disk LBA and a
four-sector low-memory bounce buffer. Protected-mode code switches into a
dedicated 16-bit code segment for the BIOS call, restores the protected-mode
stack/segments, and copies exactly 2048 bytes only after firmware success and
the expected transfer count. Firmware is never given a user/kernel destination.

The image size must fit actual drive capacity. Source extents must fit the
declared image and avoid the boot stages and each other. Invalid version,
checksum, reserved field, layout or extent halts with `BOOT_ERROR: disk_header`;
failed firmware I/O halts with `BOOT_ERROR: disk_read`. There is no fallback to
another disk or execution of unvalidated raw kernel bytes. BIOS implementations
that do not return from an interrupt are outside the software deadline boundary.

`kernel_loader_bios.asm` owns the shared ELF, memory and page-table path. The
optical wrapper keeps the existing ISO/ATAPI transport; the disk wrapper selects
EDD. This does not implement UEFI, ET_DYN relocation/KASLR, arbitrary hardware,
Secure Boot, a cloud-provider image import, or the later Files partition gate.

## Build and run

```sh
python3 scripts/build.py --output-dir build/disk_system
python3 scripts/make_boot_disk.py --system build/disk_system --output build/disk_system/xos-system.img
python3 scripts/run_qemu.py --image build/disk_system/xos-system.img --disk-boot
```

An optional `--payload` supplies an opaque install module. The builder checks
all boot/kernel inputs against one captured system manifest, copies through a
bounded 1 MiB buffer using the original manifest identities, rechecks the raw
manifest hash before publication and atomically replaces only its output image.
The receipt retains those captured component hashes even if an input pathname
changes after copying. The receipt is `built_unverified` until an actual guest run qualifies it.
`--boot-disk-backend virtio` and `virtio-transitional` select explicit QEMU
firmware transports; the kernel's independently sealed Files backend must match
the disk used for persistent I/O. A boot success alone does not qualify Files.

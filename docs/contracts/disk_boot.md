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
| At or after the complete rounded kernel source | Optional opaque RAM installation payload (version 1) |
| Next MiB boundary after all boot sources | Optional first MBR FAT32 data partition (type 0x0c) |

All integers are little endian. The 512-byte header has `XOSBOOT1` at byte 0,
u32 version and header size at bytes 8 and 12, then five u64 fields at byte 16:
image bytes, kernel offset, kernel bytes, payload offset and payload bytes.
Version 1 reserves bytes 56–63; version 2 defines this u64 as source flags, with
bit 0 selecting the file reference below and all other bits rejected. Five u64 kernel-layout values at byte 64 name the
linked start, end, rodata start, data start and bootstrap tables. Bytes 104–119
are reserved. The u32 at byte 120 makes the sum of all 128 header words zero;
remaining bytes are reserved and zero except the version 2 file reference.
This checksum detects accidental header
corruption; it is not authentication or verified boot.

Source offsets, source lengths, ELF program-header offsets and PT_LOAD file
offsets use u64 throughout admission and sector reads. A source may contain
sparse holes; only the ELF header, at most 16 program headers and segment bytes
are read. The scratch buffer remains 2048 bytes regardless of source length.
The current compatibility kernel
has its existing ET_EXEC 1 MiB entry and below-1-GiB end, with a below-4-GiB RAM
module. PT_LOAD memory and file-backed segment lengths must fit this destination
profile. The optional legacy RAM payload is at most `0xfffff800` bytes; ISO9660
retains its explicit 32-bit directory size. The
loader verifies its compiled layout against the source header and still checks
every PT_LOAD, file range, memory range, alignment, entry, overlap and W^X rule
before loading segment bytes. The header does not override kernel placement.

## File-backed installation source

Version 2 with flag 1 sets payload offset to zero and payload bytes to 128. The
128-byte record at header bytes 128–255 is copied into one small normalized boot
module. It contains `XOSBREF1` (8 bytes), u32 version 1, u32 record size 128,
u64 actual file bytes, u32 path length, u32 flags zero, a 32-byte SHA-256, and a
64-byte zero-padded path. The only accepted path is `/boot/xos-install.payload`.
The path, version, declared length and every padding/reserved byte are checked.
The native Files/FAT32 profile bounds the actual file at `0xfffffffe` bytes;
the disk container's u64 fields do not waive that filesystem limit.

The loader does not read the filesystem or make the installation file resident.
The existing supervisor-only `sys_boot_payload` returns the opaque reference;
no syscall number, boot-info layout or Files wire structure changes. File UI
opens the source with the existing immutable-content pin, verifies its complete
SHA-256 before beginning any install transaction, and reads through buffers of
at most `file::response_data_size` (3798) bytes while the pin is held. Failed, zero or oversized reads reject
the source; valid short reads make progress. Success and every failure issue
CLOSE for any acquired handle. A failed CLOSE rejects the installation result
and is not reported as successful release. The verified digest remains cached for the existing bundle marker
after source close. Legacy optical/RAM payloads retain their prior path.

The builder puts the FAT32 partition after the full boot prefix, writes its MBR
start/length and both BPB hidden-sector fields, and stores the source through the
existing FatFs host tool. FatFs discovers the first FAT partition itself. The
kernel block interface continues using whole-device LBAs; it must not add a
second partition offset. The MBR profile is bounded by 32-bit sector fields and
the formatter currently accepts 512–2048 MiB data partitions. Boot and Files
share one disk without requiring an ISO or a second work disk.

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
Secure Boot or a cloud-provider image import. The private Pumpkin storage
profile still requires its separately specified superfloppy layout; the MBR
Files profile is not evidence of Pumpkin persistent-storage qualification.

## Build and run

```sh
python3 scripts/build.py --output-dir build/disk_system
python3 scripts/make_boot_disk.py --system build/disk_system --output build/disk_system/xos-system.img
python3 scripts/run_qemu.py --image build/disk_system/xos-system.img --disk-boot
```

For a single boot and Files disk with a streamed installation source:

```sh
python3 scripts/make_boot_disk.py --system build/disk_system --output build/disk_system/xos-system.img --data-mib 512 --stream-payload --payload build/install.payload
python3 scripts/run_qemu.py --image build/disk_system/xos-system.img --disk-boot
```

An optional `--payload` without `--stream-payload` supplies an opaque RAM install module. The builder checks
all boot/kernel inputs against one captured system manifest, copies through a
bounded 1 MiB buffer using the original manifest identities, rechecks the raw
manifest hash before publication and atomically replaces only its output image.
The receipt retains those captured component hashes even if an input pathname
changes after copying. The receipt is `built_unverified` until an actual guest run qualifies it.
`--boot-disk-backend virtio` and `virtio-transitional` select explicit QEMU
firmware transports; the kernel's independently sealed Files backend must match
the disk used for persistent I/O. A boot success alone does not qualify Files.

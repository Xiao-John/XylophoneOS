# Segmented BIOS kernel and streamed executable sources

## Purpose and ownership

F02–F04 remove fixed staging windows from the normal ISO boot and executable
launch paths. Firmware still produces normalized `boot_info` v1/v2. The kernel
does not parse an application ELF, ISO directory, package or bundle. The BIOS
loader handles only its trusted kernel ELF and an opaque installation module;
application policy and ELF mapping remain in the userspace loader.

The physical allocator owns all RAM after boot. It reserves the whole linked
kernel extent, bootstrap tables and the optional module before exposing free
pages. The module lives for the boot lifetime and is read-only to userspace
through the existing supervisor-authorized `sys_boot_payload` copying interface.
There is no new application authority, syscall number or descriptor wire layout.

## BIOS kernel profile

The normal ISO contains `KERNEL.ELF`, built as `kernel_boot.elf` by stripping debug
information from `kernel.elf`. `kernel.bin` remains a raw diagnostic/legacy
artifact and is not the normal ISO kernel. The manifest binds both the selected
artifact (`boot_kernel`) and ISO name (`boot_kernel_iso_name`). Install/release
tools read these fields; historical manifests without them retain their old
`kernel.bin` / `KERNEL.BIN` interpretation.

The loader accepts little-endian ELF64, `ET_EXEC`, `EM_X86_64`, an entry at the
linked kernel start, and 1–16 program headers. Each `PT_LOAD` must have a valid
file extent, `p_filesz <= p_memsz`, non-overflowing physical/virtual extents,
compatible power-of-two alignment and no overlap with another load segment.
The current compatibility profile requires equal physical/virtual addresses.
Executable, read-only and writable segments must lie inside the corresponding
linked text/rodata/data bounds; writable executable segments are rejected.

All headers are checked before publishing segment bytes. The loader reads each
segment through a 2 KiB sector buffer, writes only its file bytes and zeroes its
memory tail. Debug/symbol tables and file holes do not consume kernel RAM.
This follows the ELF program-header distinction between file and memory extents:
[System V gABI, Program Loading](https://gabi.xinuos.com/elf/08-pheader.html).

The fixed 8 MiB file and 16 MiB memory admission limits are removed. Concrete
limits remain visible: ISO single-extent sizes are at most `0xfffff800` bytes,
BIOS transfers address RAM below 4 GiB, and this kernel is linked at 1 MiB with
its end below the compatibility userspace start at 1 GiB. This change does not
claim a relocatable kernel, KASLR, arbitrary ELF personalities or UEFI support.

## Dynamic boot layout

`kernel_layout.inc` is derived from the linked symbols. Leaf page-table storage
is a linker-owned NOLOAD extent after `bss_end`; the entry-time BSS clear cannot
erase the active tables. Its size is derived from the kernel span, including a
page-table self-coverage allowance. The bootstrap mapping covers the actual
kernel end rounded to 2 MiB. It retains null-page exclusion, supervisor-only
access, read-only executable text, read-only NX rodata and writable NX data.
The physical-memory implementation installs a separate upper-half RAM mapping;
growing RAM does not grow a low identity window into userspace.

An optional `DASH.ELF` module is placed at a 4 KiB-aligned location selected from
the complete E820 map after the kernel extent. The full sector-rounded module
must fit a usable interval without intersecting reserved firmware memory. The
normalized descriptor stores the resulting physical address and exact byte
length. There is no fixed 32 MiB payload address or size limit. The kernel also
checks range arithmetic, kernel/low-memory exclusion, supported physical width
and usable-memory containment before accepting the descriptor.

The BIOS boot image contains only its small stages, with an explicitly bounded
16 KiB loader slot below `0xc000`. This is a firmware-stage budget, independent
of kernel/module byte counts. ISO volume/record/extent errors, unsupported ELF,
I/O timeout or insufficient RAM halt before entering a partly constructed
kernel. No fallback executes raw bytes after ELF validation fails.

## Bounded installation transport

`make_iso.py` plans extents from file sizes, writes metadata and copies file
chunks into a temporary image, then atomically replaces its output. It checks
input size/time changes while copying and never constructs a volume-sized
Python byte array. `xos_bundle.build_files` hashes members while copying,
populates the directory after successful capture, validates the resulting file
with bounded slices and atomically publishes it. Failed input/format validation
leaves an existing output intact.

XOSBND1 retains the same v1 bytes, role/name/overlap/hash checks and bounded member
table. Its old 32 MiB implementation cap is replaced by the current transport
format bound. The native installer uses its existing fixed buffer and staged
file transaction for the entire module/member, including non-loadable ELF
trailers. File-service and FAT32 length limits remain separate. Kernel RAM must
still fit the complete BIOS module: installation streams from reserved RAM to
Files, not directly from optical media after firmware exit. Package authority,
maintenance leases and commit/recovery rules are unchanged.

## Common application ELF reader

`spawn`, `spawn_image_options`, `spawn_buffer`, `spawn_buffer_options` and pinned
file launches use the same inspector and page mapper. The 128 KiB whole-image
buffer and corresponding build admission check are removed. An immutable boot
catalog entry is read with at most 4 KiB per syscall; valid short replies are
continued, and zero/negative/oversized replies fail. A memory source includes
its size, so metadata reads receive the same overflow-safe bounds checks.

The kernel's existing per-call `sys_image_read` transfer cap is retained. It no
longer acts as a total executable-size cap. Segment/page/TLS/startup limits,
loader W^X checks, process authorization and construction/commit lifecycles
remain enforced. A failed read/map aborts an already created child, and never
starts a partially loaded image. Pinned file lifetime, identity receipts and
legacy positioned-read fallback retain their existing behavior.

## Verification entry points

- `tests/foundation_boot_host.py`: production memory/boot/file readers, >128 KiB
  mapped data and zero-fill, short/error/oversized replies, rollback, descriptor
  overflow/reserved ranges, >32 MiB streamed bundle/ISO exact hashes, bounded
  Python allocation and failed publication preservation.
- `scripts/build.py --output-dir build/foundation_large --capacity-probe
  --capacity-probe-mib 20`: explicit diagnostic kernel plus a 196,608-byte
  initialized boot-module extent and an 8 KiB BSS fixture.
- `tests/foundation_boot_guest.py --system build/foundation_large --output
  build/foundation_boot_guest --require-new-capacity`: actual ELF boot beyond
  the old 8/16 MiB windows, actual page permissions, dynamic >32 MiB module,
  complete installed-file hash, module execution and malformed-input rejection.

Host fixtures and emulator tests are separate evidence classes. A successful
test run must name its source/artifact hashes and memory/profile configuration;
these entry points alone do not assert that a particular candidate passed.

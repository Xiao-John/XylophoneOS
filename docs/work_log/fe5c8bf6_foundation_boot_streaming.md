# fe5c8bf6 Firmware ELF segments and streaming boot modules

## Change

F02–F04 use actual ELF load segments, an E820-selected module extent, linker-sized
bootstrap tables and a common userspace image reader. Host ISO/container builders
copy bounded chunks. The implementation removes the previous 8/16/32 MiB and
whole-image 128 KiB limits, with explicit format/address/resource bounds in
[the boot streaming contract](../contracts/boot_streaming.md).

The compatible kernel remains ET_EXEC at 1 MiB. The BIOS module remains resident
in reserved RAM; the userspace installation into Files is streamed. Kernel
relocation, optical demand streaming and physical hardware are not claimed.

## Validation in progress

The production boot/memory-reader fixture and the existing pinned file-reader
fixture passed ASan/UBSan. A 41,943,712-byte XOSBND1 container and its ISO extent
passed complete SHA-256 comparison; the streaming builder's measured Python
allocation peak was 2,112,253 bytes. Descriptor tests cover >32 MiB, reserved
ranges, outside-map placement and overflow. Existing bundle and ISO name tests
passed. The first full SDK attempt exposed a second 128 KiB admission check in
`user_build.py`; that obsolete whole-image check was removed before retrying.

An independent review reproduced whole-container RSS growth through `mmap`,
unbounded reads of oversized legacy boot-stage inputs and an unnecessary raw
kernel copy. The fixes use bounded positioned reads, preflighted stage sizes
with bounded reads, stat-only kernel sizing and chunked artifact hashes. The
host gate now exercises container parsing and oversized-stage rejection under
a 48 MiB process address-space limit, in addition to Python allocation tracing.

Guest and combined-module results will be recorded after the actual candidate
is built and tested. No former image or host-only result substitutes for that
qualification.

# F03: u64 source readers and a single boot/Files disk

## Scope and implementation

This module depends on the F01 normalized firmware map and F02 BIOS/EDD disk
profile. It completes source-size propagation through the shared ELF reader and
adds an explicit MBR/FAT32 single-disk installation profile. The fixed ET_EXEC
kernel placement and the native FAT32 32-bit file-size contract remain explicit.
UEFI, ET_DYN/KASLR and real cloud import are outside the demonstrated profile.

`kernel_loader_bios.asm` and `disk_loader.inc` now retain u64 file lengths,
program-header/segment offsets and block counts. Every file range is checked by
subtraction before copying into a bounded low-memory bounce buffer. The reader
does not allocate the whole ELF source. ISO keeps its format's 32-bit lengths.

`make_boot_disk.py --data-mib 512 --stream-payload` writes a version 2 XOSBOOT1
header, its 128-byte XOSBREF1 reference and an ordinary MBR first FAT32 partition
after the aligned boot prefix. The source file is `/boot/xos-install.payload`.
FatFs discovers the partition while the block backend keeps raw device LBAs.
The builder snapshots/hash-verifies source bytes, uses bounded copies and
atomically replaces only its output image.

`boot_payload_source.hpp`, integrated in File UI, obtains an existing Files
immutable-content pin and checks the reference, file size and full SHA-256
before any install transaction. Reads remain at most the native Files response
capacity (3798 bytes). The source
handle is closed after successful or failed installation (a failed close rejects
the installation result and does not claim release); the verified digest
is cached for the existing bundle marker. A 40 MiB source therefore needs only
the 128-byte opaque boot module, not a 40 MiB reserved boot allocation. This is
an opaque source format extension, with no syscall or Files wire ABI change.

## Verification record

Host commands already passed on the implementation branch:

```sh
python3 tests/boot_disk_host.py
python3 tests/boot_payload_source_host.py --sanitize
```

The nine image tests cover u64 lengths and offsets, source bounds, manifest input
refusal without overwriting output, deterministic artifact/manifest/payload
identity races, bounded copy memory, MBR/BPB geometry,
versioned reference binding and real FatFs import/write/reopen. The production
source-reader fixture runs under UBSan and covers valid short reads, failed/zero/
oversized reads, malformed references, SHA mismatch, pin acquisition/close
failure, release on rejected input, retained digest and legacy RAM payloads.

## Ordinary target and real guest qualification

Ordinary build `873bcdcae8996aa9` was fully rebuilt from target checkpoint
`be205d05`. The recorded compiler is GCC/G++ 16.2.0, NASM 3.02 and QEMU 11.1.3;
the guest is TCG, one CPU and 512 MiB RAM. The later image publisher identity
correction and host tests change only two host files; their tests and exact
source identities are recorded separately. Loader, kernel and File UI bytes
used below are from the new ordinary build, not an earlier-kernel overlay.

```sh
python3 scripts/build.py --output-dir build/f03_final/system
env TMPDIR="${PWD}/build/f03_final" XOS_QMP_TRANSPORT=pipe python3 tests/streamed_boot_guest.py --system build/f03_final/system --output build/f03_guest_complete
env TMPDIR="${PWD}/build/f03_final" XOS_QMP_TRANSPORT=pipe python3 tests/boot_disk_guest.py --system build/f03_final/system --output build/f03_legacy --payload build/f03_final/system/user_hello.elf
env TMPDIR="${PWD}/build/f03_final" XOS_QMP_TRANSPORT=pipe python3 tests/iso_file_kernel_smoke.py --report build/f03_final/optical_report.json
```

The unchanged optical test accesses build-only symlinks into the isolated
system output. Public exact logs, the three raw reports, host results, tool
identities, the encoded 128-byte RAM reference and a labeled manifest field
extract are frozen in `docs/reports/f03_streamed_disk_20261129/` with one flat
hash index. The original manifest remains in the build output; its original
hash is retained rather than assigning that identity to the public extract.

| Executed gate | Result |
| --- | --- |
| Single ATA boot/Files disk without optical media | Passed; MBR FAT32 starts at 2 MiB after the boot prefix |
| File-backed source size vs reserved boot module | 41,943,373 bytes installed from a 128-byte opaque boot module |
| Installation and cold restart | Passed; full installed SHA equals the source, actual ELF executes after both starts, sync succeeds, boot-prefix SHA stays unchanged |
| Source corruption | Passed; a changed final source byte is rejected before payload installation |
| u64 source addressing | Passed; actual kernel loads from disk byte 3 TiB, with ELF program headers and PT_LOAD source offsets above 4 GiB |
| u64 ELF range rejection | Passed before kernel entry; an out-of-file segment is never copied |
| Legacy RAM/EDD regression | 12/12 checks: exact 40 MiB RAM module, RO/NX kernel mapping, both Virtio firmware identities and bad-header/W+X rejection |
| Optical shared-reader regression | 2/2 checks: kernel-from-file and actual Files service |

The single-disk runner passed all six checks in one complete run. Its tested
runner checkpoint is `8c222b3e`; host image publication uses the separately
recorded fixed source. A subsequent runner-only selector `3372aad1` adds
`--backend ata|virtio|virtio-transitional`, verifies the sealed Files manifest
and uses the same disk for firmware and Files. This report keeps its original
ATA scope. The combined F03/F09 qualification must use a fresh system built
with `--virtio-block-instance 49` and a fresh report directory; the option alone
is not evidence of a Virtio Files boot.

A preliminary 512-byte IPC read window was stopped during a valid installation
because of excess IPC overhead, then replaced with the bounded native response
window before the ordinary build above. Another preliminary run passed the
positive/cold-boot checks but its corruption setup hit the host tool's deliberate
CREATE_NEW refusal (FatFs ERR8). The fixture was corrected to remove only its
disposable source before importing damaged bytes. The exact harness failure
log is retained, and the full corrected runner subsequently passed. No failed
semantic gate was converted into success or hidden behind a skipped check.

The sparse source fixture publishes its actual written-extent identities and
geometry. It does not hash or claim to publish the multi-TiB logical image.

No real ECS host, UEFI, relocation, private Pumpkin partition support or FAT32
file above 4 GiB is claimed. The existing frozen F01/F02 reports are unchanged.

## Shared-window correction after combined Virtio timeout

The first combined source `259b4b96` (equivalent public production source
`609aef3112b8250e5a8baa1b5fe2927b7c696234`) verified its complete 40 MiB +
333-byte pinned source but exceeded the unchanged 900-second installation
wait. Its failed report and original disk/log bindings remain in the separate
first combined evidence. The earlier ATA qualification above retains its
original scope; it does not qualify that failed combined Virtio run.

Source-only correction `2113b9c002022c6f354788bf1269f24cbc85c02d`, tree
`d92fdab23852368a10e25c33c7384f6cd5bb556b`, is based on F03 publication
preparation `3fb97f44`. It changes `boot_payload_source.hpp` and `file_ui.cpp`
to share `min(request_data_size, response_data_size) / 512 * 512`, currently
3584 bytes, and adds the actual production-reader regression in
`tests/fixtures/boot_payload_source.cpp`. This avoids splitting each former
3800-byte installation request into a 3798-byte read and a second 2-byte read.
The source pin, complete hash, arbitrary final short block, short-read loop and
staged commit/abort behavior are unchanged; no ABI or guest runner changes.

The ordinary and UBSan host fixtures both passed over 41,943,373 deterministic
bytes. Each hash/copy pass recorded 11,703 single-read windows with a 3405-byte
tail, complete byte/digest agreement and a larger unaligned read; the prior
short-read and rejection tests also passed. All nine boot-disk host tests
passed. The exact commands, host tools, source blobs and verbatim logs are
published in [the shared-window host report](../reports/f03_stream_window_20261129/README.md).
The calculated copy data RPC count changes from 33,113 to 23,406; this is not
a measured guest throughput result and excludes other operations and retries.

Fresh target systems and the original 40 MiB + 333-byte, 900-second guest gate
are required for the repaired combined candidate. Their outcomes will be
recorded separately after execution. This host correction does not relabel
the earlier timeout or claim a new guest pass.

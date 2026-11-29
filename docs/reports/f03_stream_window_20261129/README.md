# F03 shared streaming window: host qualification

**Host checks passed; the new target build and guest qualification are separate
work.** This report binds source-only commit
`2113b9c002022c6f354788bf1269f24cbc85c02d`, tree
`d92fdab23852368a10e25c33c7384f6cd5bb556b`, on F03 publication preparation
`3fb97f44628872eb8cfb2a20d8b470527fd11a9d`. The later documentation commit does
not change that tested source identity.

## Failure that prompted this change

The first combined candidate used local source
`259b4b962ba48e509e72332fe1e74bb4520ec1c8`, corresponding to public production
source `609aef3112b8250e5a8baa1b5fe2927b7c696234`. Its modern Virtio Files
installation verified the complete 41,943,373-byte pinned source but did not
reach `[files] dash installed bytes=41943373` within the original 900-second
installation wait. That run remains failed. It did not reach the later cold
boot, corrupted-source or sparse-u64 checks. Its separate first-attempt evidence
is retained under `docs/reports/foundation_combined_first_20261129/`; this report
does not rewrite those bytes or transfer an earlier ATA result to that run.

Source inspection found that File UI requested 3800 bytes for a full staged
write, while the pinned source reader could return at most 3798 bytes per Files
response. Every full installation window therefore required a 3798-byte read
and another 2-byte read before its write. The lengths also did not follow the
current 512-byte sector size. Sequential `read_at` retains the live FatFs file
cursor, and a same-cluster or forward `f_lseek` continues from the current
cluster; no per-window restart from the chain head was found in this path.

## Production change and preserved behavior

`boot_payload_source.hpp` now defines one window as
`min(file::request_data_size, file::response_data_size) / 512 * 512`, with a
nonzero compile-time check. The current result is 3584 bytes. `file_ui.cpp`
uses that same constant for `dash_buffer`, so admission hashing, bounded source
reads and staged installation share the window.

The source and final tail can have arbitrary byte lengths, and callers can
still read at unaligned offsets or request more than one window. Valid short
reads continue until the requested bytes are complete. The immutable pin,
complete source SHA-256, bounds and malformed-input checks, close behavior,
staging transaction, commit and abort logic remain unchanged. This is an
internal transfer-size change; no syscall, Files message layout, authority or
file-size limit changes. A whole-sector window length does not assert that
every bundle member starts at a sector boundary.

Only two production files and the production-reader fixture changed in the
source commit. The guest runner, its 41,943,373-byte payload and both original
900-second source-admission and installation waits remain unchanged.

## Executed host checks

The ordinary and UBSan fixtures include the actual production source reader.
Their new deterministic 40 MiB + 333-byte case records each transport call
during admission hashing and a subsequent complete sequential copy. It checks
every copied byte, the complete admitted and copied digests, one transport read
per full window, and the final short block. It also checks a 7185-byte request
at offset 511, which takes three bounded reads and returns exact bytes.
Existing short-read, zero/error/oversized response, malformed reference,
digest mismatch, pin/close failure, cleanup and legacy RAM cases remain.

| Executed check | Result |
| --- | --- |
| Production source reader, ordinary host build | Passed; 11,703 transport reads per hash or copy pass, final block 3405 bytes |
| Same production source reader under UBSan | Passed with the same observed call counts and bytes; no sanitizer failure |
| Boot-disk host suite | 9/9 passed: u64 source extents, bounded image copying, publication failure/race preservation, MBR/BPB/reference binding and actual FatFs import/write/reopen |

The actual host tools were Debian C++ 14.2.0 and Python 3.12.14. These are host
tests, not target GCC or QEMU qualification. Exact commands and source blobs
are in [review_report.json](review_report.json):

```sh
python3 -u tests/boot_payload_source_host.py --out build/f03_window_host_ordinary
python3 -u tests/boot_payload_source_host.py --sanitize --out build/f03_window_host_ubsan
python3 -u tests/boot_disk_host.py
```

## Call-count calculation, separate from measured host behavior

For the unchanged 41,943,373-byte payload and full successful transport
responses, the source loops imply the following counts. These are calculations
of Files data calls, not device I/O counters or measured guest speedups.

| Phase | Previous windows | Shared 3584-byte window |
| --- | ---: | ---: |
| Initial full-source hash reads | 11,044 | 11,703 |
| Copy reads | 22,075 | 11,703 |
| Staged copy writes | 11,038 | 11,703 |
| Copy reads plus writes | 33,113 | 23,406 |

The previous copy consists of 11,037 full 3800-byte windows and a 2773-byte tail;
the full windows each require two reads. The new copy has 11,702 full 3584-byte
windows and a 3405-byte tail. This removes 9707 copy data calls, while the
smaller hash window adds 659 initial hash reads. Open, metadata, magic-prefix,
commit, block-backend and possible short-read retry calls are outside this
calculation. No elapsed-time improvement is claimed here.

## Evidence and next qualification

[reader_ordinary.log](reader_ordinary.log), [reader_ubsan.log](reader_ubsan.log),
[boot_disk_host.log](boot_disk_host.log) and the source-time review report are
verbatim copies of the independent host outputs. No host path replacement,
line-ending change or log summarization was applied. Their original byte
hashes are therefore the same hashes recorded in the one flat
[manifest.json](manifest.json), which covers every other file in this directory.
The review report describes the source-only checkpoint when it was created;
this subsequent documentation commit adds the public copies.

The repaired combined source will receive fresh systems and independent guest
outputs under the unchanged runner conditions. Those results belong to the
new combined report. This directory records no repaired guest pass, cold-boot
pass, hardware qualification, throughput measurement or completed combined
qualification. Earlier frozen F03 and first combined reports keep their
original source identities and outcomes.

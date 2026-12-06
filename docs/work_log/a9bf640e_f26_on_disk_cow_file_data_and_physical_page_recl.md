# F26 on-disk COW file data and physical page reclamation

## Baseline and scope

Local implementation starts at PR #580, `c32ea349d3167d69fd2ffb67dbe4069672e30868`,
on `codex/f26-paged-file-data`. Publication is stacked on the Files service
PR #597, `ddef1de8273519070abd6fa14a95519ef3d2933a`; its constexpr constructors,
`volume::synchronize()` and explicit u32 decoded name length are preserved.
`application_files.md` also preserves that service branch's integration notes.
No Files/SDK/service implementation or `scripts/` file is changed by this slice.

The previous file root embedded at most 24 data pages, so large logical offsets
did not provide useful actual application capacity. This slice puts real data
and COW radix nodes on disk and makes their allocation reclaimable. Public
`file_store` method signatures and `file_info`, permissions, persistent IDs,
content generations, replace and retained-orphan behavior remain intact.

## Production changes and decisions

- Volume v2 seals metadata/data geometry in checkpoint fields at offsets
  152/160. Metadata snapshots use only blocks 2–65; data/index starts at 66.
  Current profile is at most 65536 physical blocks (256 MiB), reduced to the
  region's available size. Metadata wrapping never enters this data region.
- Catalog v3 stores file metadata, hashed tree roots and an allocation bitmap,
  without data payload. Nine 64-way levels of 4 KiB radix nodes cover full u64
  byte offsets. Parent/root references bind block content with SHA-256, and
  nodes also encode owner object, level and logical page prefix.
- Writes reserve all new payload and distinct COW path blocks before any disk
  write. Allocation excludes both current durable references and candidate
  references. Replacing a candidate-only node in place is permitted; a node
  still in the current durable root is always copied first.
- Data/index staging is flushed together with the candidate metadata snapshot
  by the existing first barrier. New header plus second barrier then publish
  the root. No extra flush is added. First-stage failure is `not_committed`;
  attempted header publication failure is `outcome_unknown`, followed by
  recovery rather than replay.
- Old root-only pages become available to the next transaction after successful
  publication. Truncate previews the exact changed paths, removes whole pages
  and COW-zeros a partial tail. Unlinked/replaced retained objects keep all
  data until final release; recovery reclaims unretained durable orphans.
- Recovery verifies every reachable node/data digest, ownership/path, EOF tail,
  physical reference uniqueness and exact equality of reconstructed/persisted
  bitmaps. Bad data or sealed invalid geometry cannot select an older root.
- Old volume v1/catalog v1/v2 remains readable for export; file catalog mutations
  return `invalid` without rewriting the old image. Legacy orphan entries are
  hidden in that read-only view. New files initialize only a fresh volume; no
  silent conversion occurs. The new contract documents concrete export/import
  commands, sparse handling, new-volume identity and remaining manual steps.

Changed production files are `application_volume.hpp/.cpp` and
`application_files.hpp/.cpp`. The existing Files host fixture's obsolete 96 KiB
capacity assertion now checks real whole-pool reservation; all other permission,
reference and replacement coverage is retained. New direct checks are
`tests/application_paged_host.py` and its production-linked C++ fixture.
Contracts are `application_paged_files.md`, updated `application_files.md` and
the volume geometry note in `application_volume.md`.

## Direct validation

Host tools are GCC/G++ 14.2.0 and Python 3.12.16. Build/output paths are external;
all artifacts occupy about 10 MiB. No shared build, SDK rebuild, guest lease,
sanitizer expansion or performance matrix was used.

```sh
python3 tests/application_paged_host.py --output "$XOS_F26_OUT/paged_final"
python3 tests/application_files_host.py --output "$XOS_F26_OUT/files_initial"
python3 tests/application_volume_host.py --output "$XOS_F26_OUT/volume_initial"
```

The paged production fixture passes four groups: actual 3 MiB in an 8 MiB pool,
three full generations with byte-for-byte recovery, 1 TiB sparse cross-page I/O,
truncate tail/re-extension, persistent ID/orphan reuse; nine persistence cuts;
four corruption/read-error cases; legacy v1/v2 read-only export. Every block
write checks that current data, metadata snapshot and current header are not
overwritten. There are 62389 assertions including these per-write checks. Each
large write uses exactly two flushes and leaves its metadata snapshot below
4 KiB for this fixture. The working `file_store` object stays below 256 KiB.

Existing file fixture groups all pass: identity/permission/sparse, capacity,
four atomic replacement cuts, malformed root, open lifetime and two orphan-close
cuts. Existing volume fixture passes 2038 checks including its seven persistence
boundaries, wide coordinates, corruption and snapshot reuse. Production sources
also compile under host `-Wall -Wextra -Werror -Wconversion`.

The final publication gate additionally compiles exactly the two production
storage `.cpp` units with the fixed SDK's `x86_64-elf-g++ (GCC) 16.2.0`.
The command imports `COMMON_FLAGS` and `X86_FLAGS` directly from
`scripts/toolchain.py`, adds `-I src/shared/include -I src/user/include`, and
compiles each source with `-c` to the external `target_strict` directory.
Both native objects pass, including `-Wconversion`, `-Wshadow` and `-Werror`;
no production correction was needed. The external `target_strict/report.json`
records compiler identity, exact command, source hash and both exit statuses.
Code search confirms no remaining `max_file_pages` references in `src`, `tests`
or `scripts`. This is a two-object target compilation, not a full build or guest.

Paged report SHA-256:
`1d1372c67d55ea30081707b4ba20562299a5c6299da85c949f2e350788276647`.
Files report: `b35236df74c13d1343d8094f4e0f4feb12e417bcef6504eea3af45038245a4ec`.
Volume report: `2eb4b60c5c6b33f548e50e7bbccc9c18195948730c90c40b8b4a03f644344018`.
The reports bind the production source hashes; the new runner checks its snapshot
again after execution. No failing current check remains.
Staged public-path scan is `PUBLIC_READY` for all 11 files; whitespace check passes.

## Actual offline consumer

The existing C++ regular-file tool was built once against the same production
core, without changing the wrapper or tool:

```sh
c++ -std=c++17 -O2 -Wall -Wextra -Werror -D_FILE_OFFSET_BITS=64 \
  -I src/shared/include -I src/user/storage -idirafter src/user/include \
  scripts/application_volume_image.cpp src/user/storage/application_volume.cpp \
  src/user/storage/application_files.cpp -o "$XOS_F26_OUT/offline/application_volume_image"
```

An exclusively created 4096-block regular image was formatted and initialized,
then `large` was created. Twenty-four `file-put` commands each imported 128 KiB
at offsets `index*131072`; their byte pattern was `(byte_index*17+index*29)%251`.
Twenty-four separate `file-get` processes reopened/recovered the image and
exported those chunks to fresh files. All 3145728 bytes matched, with SHA-256
`6eb245f0ed9dd1b3f8084d8697f0ab44b815b20f796601b3c5f9d1b649c309f6`.

Another put/get wrote `edge` at offset1099511631870 and verified four zero hole
bytes followed by that exact content. `file-stat` and `inspect` completed the
55 actual CLI invocations. The external offline report hash is
`c3ccc1226f5038db4cc6951ea89156a6178488471af3bb63c8abe4c3226a72b0`.

## Boundaries and handoff

The current profile has 32 objects, a finite shared physical pool, COW temporary
capacity requirements, serialized owner access and a flat namespace. It does
not provide unbounded payload capacity, automatic extent-export CLI, online
format upgrade, multiwriter transactions or shared mapping pins. Sparse offsets
do not reserve physical capacity. Reads that fail return actual zero, so callers
must discard partial output. Checksums are not authorization or DMA completion.

The next coordinated guest combines this core with the actual Files service,
4Kn NVMe and device-recovery path. Host durability injection and offline fsync
results do not claim hardware power-loss, guest, SMP or performance qualification.
Publish immediately on the service parent; do not wait for that combined guest.

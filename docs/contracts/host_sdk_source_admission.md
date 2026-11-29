# Host SDK and source admission

2026-11-29. This contract covers host-side SDK qualification and optional
newlib source admission. It does not allocate a syscall, change the application
ABI, replace the default glibc runtime, or qualify a new SDK release.

## Independent authority before execution

`scripts/build_glibc_host_sdk.py validate` requires all three arguments:

- `--expected-archive-sha256`: the binary archive's independently authenticated digest.
- `--expected-source-archive-sha256`: the matching source archive's independently authenticated digest.
- `--expected-source-commit`: the exact 40-character source commit.

The Python `qualify_archive` and `validate` functions require the equivalent
keyword arguments and have no self-authenticating default. The caller obtains
these identities from its trusted producer or an authenticated release record.
Copying values out of the candidate's `package.json`, `SHA256SUMS` or inner file
manifest does not establish trust. Those files still serve as consistency
inventories after independent admission.

The build command captures the committed source identity before the build. It
hashes the known output filenames produced by that trusted build and supplies
those values directly. Standalone validation cannot claim that producer role.

Recovery first authenticates GitHub release asset IDs, sizes and API digests,
the tag commit, and the five-asset inventory. The successful download command
prints `receipt_sha256` after writing `download-receipt.json`. A separate
qualification step requires `--expected-receipt-sha256` from that authenticated
step or a verified immutable job handoff. It verifies the receipt before
parsing it, supplies its original API archive digests and tag source commit to
SDK admission, and checks the receipt again after qualification. An arbitrary
candidate directory cannot nominate its own receipt digest. Publication is a
separate operation; the caller must authenticate a cross-job handoff before
entering the existing `publish` function.

## Snapshot, extraction and sandbox

`scripts/host_archive.py` checks regular-file type and size through a descriptor
opened with `O_NOFOLLOW` and `O_NONBLOCK`. It copies with bounded reads into a
new private directory, checks the exact independently expected digest and
descriptor identity, and removes a failed copy. Both SDK archives are admitted
before the binary tar is parsed. Only the authenticated private copy is
extracted, so later replacement of the supplied path cannot change executed
bytes. Inputs are rechecked after the consumer run before reporting success.
Descriptor metadata is a supplemental change detector: same-size writes can
share timestamps. Equal metadata never authorizes input bytes. The independent
SHA-256 must match exactly the bytes written to the private snapshot, including
when the supplied file is rewritten during copying without a metadata change.

Extraction requires one expected root. Parent traversal, foreign roots,
duplicate members, sparse/device/FIFO entries and writes through archive-created
symlink parents are refused. Hard links must reference an earlier regular
member in the same root. Absolute symlink targets used by existing SDK rootfs
trees remain stored as symlinks; extraction never follows them on the host.
File modes preserve permission bits, excluding set-ID bits. Directory modes
are restored after their children have been extracted.

Default host archive budgets are 8 GiB per compressed input, 250,000 yielded
members, 4 GiB per file, 32 GiB total expanded member bytes, 4,096 bytes per
name, and 32 MiB aggregate names/link names. Extended headers are limited to
1 MiB each and 8 MiB in aggregate before tarfile consumes their bodies. JSON
documents are limited to 32 MiB; the recovery checksum list is limited to
4 KiB. These are explicit current host-tool budgets, not architecture limits.

The validator never executes the candidate's outer `xos-sdk` launcher. Repository
code selects the host Bubblewrap executable using the system executable path
and constructs the complete command. It exposes only the authenticated SDK
rootfs read-only and one initially empty writable consumer directory. It
creates user, PID, network, IPC and UTS namespaces, drops capabilities, starts
a new session, creates a synthetic `/dev`, mounts a new `/proc`, and uses a
temporary home and `/tmp`. Neither the host root/home nor host `/proc` is bound.
The host subprocess environment is restricted before Bubblewrap starts; the
guest environment is cleared and populated with fixed SDK paths. Standard
input is closed and additional descriptors are not inherited.

The installed `/opt/xos/bin/xos-sdk-smoke` then executes inside that boundary.
The consumer result is read only from a real consumer subdirectory and a
bounded regular file, checked against the admitted identities. It remains a
qualification result for those bytes, not a replacement trust root. There is
no fallback to the candidate launcher, host execution or a network-enabled
mode when namespaces are unavailable. A compatible Linux/Bubblewrap host is
required; the sandbox does not claim to protect against a compromised host
kernel or a compromised trusted producer.

The namespace and mount semantics follow the
[Bubblewrap upstream option documentation](https://github.com/containers/bubblewrap/blob/main/bwrap.xml).

## Optional newlib source

`src/ports/newlib/source_lock.json` is the reviewed trust input for ordinary,
threading and UTF-8 newlib builds and source correspondence packaging. It pins
newlib 4.6.0.20260123 to 9,208,322 bytes and SHA-256
`6ff27e3bf022666f43f7802255be680eeff722ac181b1725d21e2e8318604ee3`.
These exact official bytes were read again over HTTPS on 2026-11-29 and agree
with the previously recorded threading/UTF-8 pins. The
[upstream index](https://sourceware.org/pub/newlib/) identifies this version and
the [archive](https://sourceware.org/pub/newlib/newlib-4.6.0.20260123.tar.gz).
No upstream signature verification is claimed. Future pin changes require a
reviewed repository change, not a checksum downloaded beside the candidate.

`scripts/newlib_source.py` admits local or downloaded bytes through the same
snapshot primitive before extraction. Downloads may redirect only within the
official HTTPS host, never resume unverified partial data, and do not publish
the destination until exact size and digest verification succeeds. Failed
downloads are removed; existing destinations are not overwritten.

The optional `build_newlib.sh` entry remains and forwards arguments to
`build_newlib.py`. `--archive` selects a local locked archive; omission downloads
the locked URL. `--output` must be a new directory; omission creates a unique
private directory under `CACHE` or the repository cache. The threading and
UTF-8 builders likewise require fresh output. A pre-existing source tree,
configure script, build Makefile or prefix is never an authenticated cache hit.
Newlib extraction additionally limits members to 20,000, a file to 32 MiB, and
total expanded bytes to 256 MiB. No upstream configure/make executes before
admission. These builds intentionally execute the subsequently authorized
source with the caller's selected toolchain; they are not advertised as the
SDK consumer sandbox or as guest qualification.

`package_release_sources.py --newlib-archive` uses this same lock, includes it
in correspondence materials, and no longer accepts arbitrary temporary bytes
with an observational hash. This does not retroactively prove the provenance
or per-member licensing of historical prebuilt libraries. Existing source
notices and the licensing open items remain in force.

## Regression and qualification boundary

`tests/test_host_sdk_admission.py` rejects self-consistent candidate tampering,
wrong independent identities, unsafe extraction, archive drift and report
symlinks before a successful qualification can be produced. Regressions also
model identical metadata across real same-size rewrites, require digest
rejection before extraction/execution, and verify partial-snapshot cleanup.
Its runtime
sandbox test constructs a minimal rootfs from trusted host `/bin/sh`,
`readlink` and their `ldd` dependency closure. It checks token removal, host
sentinel invisibility, read-only SDK mounts, consumer writes and a distinct
network namespace through the production command builder. It is a sandbox
boundary test, without an SDK rebuild or QEMU guest.

Run `XOS_REQUIRE_SANDBOX=1 python3 tests/test_host_sdk_admission.py sandbox_runtime_tests -v`
on a host that supports the required namespaces. Strict mode fails if the
boundary cannot be established. Ordinary local runs may explicitly skip this
one runtime check when the host denies namespace creation; such a skip cannot
qualify the sandbox or a release. Full C/C++ consumer and QEMU qualification
remains a separate required release gate.

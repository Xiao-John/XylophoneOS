# F04 large dynamic ELF guest qualification

The full system built from local commit `82ac264b6919da71ab81d4bac0ad504b563e7fac`
(tree `df0b0a62c399631ce65bb354be32b16a72feb7b8`) passed the real Files/VM guest gate
on 2026-11-29. System build ID: `c71af3e9e791a130`. The full system receipt binds
source hashes, tool identities, native SDK files, kernel and ISO artifacts.

The guest passed all three checks: four authenticated immutable object pins,
including a bootstrap and PT_INTERP main each exceeding 128 KiB; exact file-byte
mapping and BSS zero fill for the interpreter, main and DSO with an executed RX
entry; and two separate RO-write/NX-execute faults with exact PID/address checks.
Each completed or faulted probe returned to resource baseline `[129483, 3, 1]`.
The linked fixture interpreter is a PIC test entry, not GNU rtld. This evidence
does not requalify the full glibc dynamic release, TLS/fork/exec or frozen SDKs.

`host_report.json` binds the 39 ordinary and 39 ASan/UBSan closure cases, exact
producer-length checks and linked fixture digests used by this guest. LeakSanitizer
was disabled. The independent static reader/media gate is recorded in the work
log and is outside this evidence directory's guest scope.

## Exact bytes and public derivatives

`guest.serial.log`, `compile.log`, `qemu.log` and `dynamic_reader_roots.hpp` are
verbatim captured bytes. JSON receipts and `build.log` are public derivatives:
host source/tool/temp prefixes are parameterized using the `${XOS_*}` names
listed in `original_hashes.json`. No source/artifact SHA-256 field, test outcome,
error, guest address or resource count was edited. The deterministic gzip wraps
the path-parameterized system receipt. Original receipt and binary digests are
retained in `original_hashes.json`; local originals remain under the named
relative `build/` paths. Probe, ISO and SDK binaries are referenced by digest and
are not duplicated in Git. These are derived reports, not byte-identical copies
of the original JSON receipts. `manifest.json` indexes every published file.

Reproduction entry points:

```sh
python3 tests/dynamic_closure_host.py --output build/f04_dynamic_host_final
python3 scripts/build.py --output-dir build/f04_system
python3 tests/foundation_dynamic_reader_guest.py --system build/f04_system --fixture-build build/f04_dynamic_host_final --output build/f04_dynamic_guest_1
```

Use new output directories for subsequent runs. This source qualification is
identified by the local commit/tree and exact source hashes; remote publication
may assign a different commit identity. Later module integration requires its
own matching build and qualification and must not relabel this result.

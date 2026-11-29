# d201ccfe F04 dynamic ELF bounded readers and large closure admission

## Scope and behavior

Base: `3c5ffdfa5fa48499618962b728dfd6a0d7e97cb8` (main after #476).
This module removes the remaining 128 KiB dynamic bootstrap/controller admission
checks, shares the bounded transport between static and dynamic readers, and
makes producer/bootstrap runtime layout checks agree. It changes no public wire
layout, syscall number, authority, generation policy or SDK default profile.

The common reader continues valid short replies and rejects empty/oversized
replies and arithmetic bounds before advancing. The pin cache publishes only a
complete line. Bootstrap admission still checks the authenticated generation's
16 MiB object limit and static mapped-page/TLS/segment budgets. The producer uses
random file reads and rejects actual lengths differing from the manifest;
previously appended bytes beyond the approved prefix could escape preflight's
length check. Runtime pin length validation already rejected that mismatch.

Implementation and compatibility details: [dynamic reader contract](../contracts/dynamic_reader.md).

## Actual checks before guest integration

Commands from this source worktree:

```sh
python3 tests/dynamic_closure_host.py --output build/f04_dynamic_host_final
python3 tests/foundation_boot_host.py --output build/f04_static_reader_1
python3 -m py_compile tests/foundation_dynamic_reader_guest.py tests/dynamic_closure_host.py scripts/build_dynamic_program.py scripts/build_installed_dynamic_tls.py
git diff --check
```

The dynamic host gate used the locked x86_64-elf GCC/G++ 16.2.0, Binutils
2.47.20260726 and NASM 3.02 from the prepared SDK. Its 39 cases passed in both
ordinary and ASan/UBSan modes (78 executions). All four linked roles have real
initialized LOAD segments larger than 128 KiB; the dynamic roles include BSS.
Producer preflight accepted the exact large closure and rejected appended and
truncated objects. The static-reader/media gate passed nine checks, including
ASan/UBSan boot/file reader cases. LeakSanitizer was not run in this executor.

Raw reports and logs are in the named build directories. The source hashes in
the reports bind the actual inputs; they are not retagged historical evidence.
An initial new negative test expected a later `header` error but the existing
identity layer correctly rejected W+X as `writable_identity` and invalid extents
as `bounds`. That failed harness run remains in `build/f04_dynamic_host_1`; the
test now checks both the exact earlier identity result and the common bootstrap
inspector's `header` rejection. It did not require weakening production checks.

## Actual guest validation

The module owner received the serial target-build/QEMU slot and built the frozen
local source at `82ac264b` using the recovered SDK. Before the build, the strict
guest fixture syntax check found a missing clock ABI include; that one-line fix
is included in this qualified source. The complete system and guest gate passed:

```sh
python3 scripts/build.py --output-dir build/f04_system
python3 tests/foundation_dynamic_reader_guest.py --system build/f04_system --fixture-build build/f04_dynamic_host_final --output build/f04_dynamic_guest_1
```

System build ID: `c71af3e9e791a130`; kernel ELF: 976,096 bytes.
The system manifest SHA-256 is
`d82693df4b9b9f67ccb47e2c3874cededce94b65ed1f3d76910d467d27a72764`;
the ISO SHA-256 is
`bf149fbcac87125e5fe18c9b923e4aa9d5596fcedc4ccb5a8557118e5e506cfd`.
The guest's three checks passed: real Files verification of four large pins;
three byte-exact mappings with BSS zeroing and RX execution; and the two separate
RO-write/NX-execute faults with exact fault PID/address checks. Every run returned
to the captured resource baseline `[129483, 3, 1]`. Raw serial output, probe ELF,
compile command, report and flat SHA-256 manifest are in
`build/f04_dynamic_guest_1`; the full matching system receipt is in
`build/f04_system`. The target/QEMU slot was released after this run.
The [public evidence freeze](../reports/f04_dynamic_guest_20261129/README.md)
preserves raw serial bytes, full source/artifact bindings and original hashes;
JSON host paths are explicitly parameterized derivatives with a flat manifest.

The gate requires exact host fixture/source bindings. If integration changes
shared headers, rerun the host gate into a new output directory first.
It deliberately does not call its fixture interpreter GNU rtld. Full GNU dynamic
C/C++ startup, TLS/fork/exec and release combinations retain their independent
integration gates. Root owns the shared state update, public evidence freeze,
PR review and merge; no remote write was made by this module owner.

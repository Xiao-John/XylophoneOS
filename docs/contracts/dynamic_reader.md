# Dynamic ELF bounded readers (F04)

The static loader, native dynamic controller and native bootstrap use the same
bounded chunk transport. ELF inspection remains in userspace. The interpreter,
PIE and libraries retain their authenticated generation, immutable Files pin,
dependency/version checks, W^X, TLS, relocation and mapping budgets. No syscall,
startup record or generation wire layout changes in this module.

## File length and metadata admission

The former 128 KiB bootstrap/controller file checks were stale after the common
static reader stopped buffering whole images. They are removed from the live
controller and the corresponding build producers. Dynamic bootstrap length is
now checked against the existing generation per-object limit of 16 MiB; the
64 MiB aggregate file and 128 MiB mapping budgets remain. Static segment/page/TLS
limits are independent of file length and remain enforced.

`inspect_bootstrap` is shared by live closure admission and the host producer's
preflight. It uses the production static ELF inspector and rejects any LOAD
overlap with the reserved worker arena or read-only startup capsule. An approved
digest never authorizes writable identity metadata, W+X, overflow, truncated
segments or a reserved-address collision. The old static-only entry continues
to reject PT_INTERP/ET_DYN.

The host preflight now reads bounded ranges from the open file instead of
constructing a whole-file vector. Its actual file length must exactly match the
approved object length before hashing; a valid prefix with appended bytes is
rejected. The preflight does not replace runtime pinning: runtime still checks
the same immutable open description used for all verification and copying.

## Transport and failure behavior

`src/user/loader/read_chunks.hpp` bounds every offset/length using subtraction,
limits each transport request, and accepts a valid short reply by advancing only
the bytes received. Zero bytes before completion and oversized replies fail
immediately. A negative transport error remains unchanged. Null destinations
with nonzero lengths fail before I/O; an empty read at EOF is valid.

The boot reader retains its 4 KiB syscall cap. Files transports retain their
protocol response cap. Dynamic closure pins keep a 4 KiB cache independent of
image length; a cache line becomes valid only after every requested byte arrives.
The bootstrap now accepts valid short positioned replies with identical rules.

The controller's one absolute deadline, operation identity, uncertain-result
quarantine and retained-token behavior are unchanged. The chunk helper owns no
authority, retries no failed side effect, and never reopens an object by path.
Static legacy seek fallback remains isolated from dynamic positioned pins.

## Reproducible validation

- `tests/dynamic_closure_host.py --output build/f04_dynamic_host` builds real
  bootstrap/interpreter/PT_INTERP main/DSO fixtures with 196,608 initialized LOAD
  bytes per role, plus dynamic BSS. It runs production identity, generation,
  closure and ELF code in ordinary and ASan/UBSan modes. It includes large-tail
  authentication, short/invalid replies, overflow, exact-length producer checks,
  permissions, TLS, versions, deadlines, revocation and uncertain close behavior.
- `tests/foundation_boot_host.py` exercises the production static memory, boot
  and file readers with the same chunk transport, including map rollback.
- `tests/foundation_dynamic_reader_guest.py --system SYSTEM --fixture-build HOST
  --output OUTPUT` uses the exact linked fixtures from the host run. It verifies
  four large objects through real Files pins, maps three dynamic images,
  compares file bytes and BSS, executes a PIC entry, checks exact RO/NX page
  faults and verifies resource recovery. Its fixture interpreter is not GNU
  rtld; this gate does not claim complete glibc-runtime qualification.

Test entry points are not execution evidence. Each result retains its actual
source hashes, SDK/system identity, tools and scope. The prior frozen runtime
and release qualifications are unchanged.

# 2717a160 F07 VMA placement and configured capacity

## Scope and decisions

Base: `3c5ffdfa5fa48499618962b728dfd6a0d7e97cb8` (main after #476).
The baseline already unified interval ownership, page continuations, pin/COW
lifetime and rollback. This module fills its remaining placement/policy/query
gaps without inventing a second ledger or replacing the tested transactions.

- `vma::map::find_gap` handles aligned bounded placement against all owners;
  the anonymous facade supplies its existing authorized arena and preserves
  exact-nonreplace semantics. The map accepts the lower canonical range;
  interface compatibility windows remain explicit policy and authority.
- Anonymous/other metadata ceilings are independently configured in 32–4096,
  defaulting to the existing 256/512. Both control actual storage and admission.
  System/native/threading/glibc builders generate matching policy headers and
  bind selected values into the source identity and resource manifest. A client
  compiler cannot silently override its installed profile.
- sys67 operation 6 adds a separate 128-byte capacity output with strict format,
  actual classification counts/bytes and actual limits. Operation 0 and the
  64-byte input remain unchanged; an old kernel rejects the new operation.
  Native C++ and glibc C wrappers expose the same layout and raw error domain.
- Output preparation uses the existing real COW transaction, checking every
  page before publication. The added host case exposed the default process
  resource translation (-5) for sys67 copyout OOM; sys67 now returns its own
  resources value (-4). No partial output or reference survives failed staging.

The implementation changes the generic map/facade, small sys67/query/return
sections of `tasks.cpp`, shared policy/VM ABI, SDK wrappers/builders and focused
tests. F05/F06 own process/thread lifecycle and arena changes; F07 does not alter
those dispatch branches. The new query requires kernel authority because it
must inspect the live admitted owner map and serialize output/COW publication.
ELF layout and allocator policy remain in userspace. Full format, errors and
limits are in [the VMA contract](../contracts/virtual_memory_areas.md).

## Actual host verification

```sh
python3 tests/foundation_vma_capacity_host.py --output build/f07_capacity_host_final
python3 -m py_compile scripts/build.py scripts/user_build.py scripts/build_glibc_sdk.py scripts/build_threading_sdk.py tests/foundation_vma_capacity_host.py tests/foundation_vma_capacity_guest.py
c++ -std=c++20 -ffreestanding -fno-exceptions -fno-rtti -Wall -Wextra -Wconversion -Wshadow -Werror -fsyntax-only -I src/shared/include -I src/user/include tests/fixtures/foundation_memory/vma_capacity_guest.cpp
git diff --check
```

The host gate passed 21 logged stages using Debian GCC/G++ 14.2.0. Four actual
compiled policies (32/32, 256/512, 512/1024, 4096/4096), each in ordinary and
ASan/UBSan mode, performed 192,000 page-model differential operations. Checks
cover interval state and gap selection, overflow/alignment/canonical bounds,
independent full budgets, failed splits with unchanged map, merging at capacity,
live device-owner changes during anonymous publication, hidden commitment and
metadata accounting. Profile generation matches manifests; conflicting and
invalid profiles are rejected. C and C++ output layout and the glibc C helper
compile were checked. LeakSanitizer was disabled, not declared passed.

The same run passed real-PTE COW copyout cases: failure during the second output
page's replacement, complete rollback of both original references and content,
successful parent/child isolation, a read-only trailing output page, and exact
physical recovery. The existing production VMA lifecycle suite also passed with
ASan/UBSan, including pin refusal, heap/PTE allocation rollback, owner retirement,
grant/continuation teardown and its separate 20,000-operation VM1 model sequence.
Raw logs, selected policy headers, binaries, source hashes and flat manifest are
in `build/f07_capacity_host_final`. Earlier completed host iteration remains in
`build/f07_capacity_host_1`; it predates the installed C query wrapper. The initial
copyout test failure identified the -5/-4 error-domain issue above and was fixed
before either recorded host qualification; no passing report was relabeled.

## Target integration checkpoint

The guest fixture and runner are implemented and pass strict syntax checks.
The first full 512/1024 system build from `12f17fc1` succeeded (build ID
`c977209dab218cef`). Its initial guest attempt failed before QEMU: the private
FatFs host compiler snapshot included `resource_capacity.h` but omitted its new
`resource_profile.h` dependency. `build/f07_capacity_guest_1` and its driver log
retain this failure; it is not a kernel/guest pass.

The correction snapshots and hashes both headers in `work_disk.py` and
`xypm_image.py`, includes the dependency in packaged host sources and requires it
in the release devkit gate. Both cache suites pass, including invalidation when
only the profile changes and preservation of exact captured source bytes. This
is separate commit `4f791acf` so F08's shared profile work can take the dependency
fix independently. The guest now also compares its **compiled installed SDK
macros** against the live query and checks kernel/SDK header and manifest equality.

At this corrected source-freeze checkpoint the actual guest checks have **not yet
run**. A new full system build is required; the earlier system manifest is not
rewritten or reused as a qualification of changed source:

```sh
python3 scripts/build.py --output-dir build/f07_system_extended_final --vma-anonymous-capacity 512 --vma-other-capacity 1024
python3 tests/foundation_vma_capacity_guest.py --system build/f07_system_extended_final --output build/f07_capacity_guest_final
```

It checks strict/legacy requests, cross-page output rejection and aliasing,
hidden/decommit/recommit state, W+X denial, exact fragment exhaustion, rollback,
full-table merge/split and final resource recovery. Actual final results and public
evidence are recorded below. F08's independently implemented FD
profile uses the same resource helper; the merge owner must preserve its FD
arguments while combining these VMA keyword arguments and generated macros.

The corrected `e943c849` build (`c549ae9dbb344d96`) ran the actual probe through
its complete success line and exit 0. Its runner then rejected that line because
`check_result` requires exact complete markers, while the caller supplied only
the short prefix. `build/f07_capacity_guest_final` retains that failed validation
and raw serial. The correction constructs the entire expected line from the
bound policy. Because the verifier stopped before its external resource check,
that attempt is not promoted to a complete passing gate. The subsequent source
gets a new full build/output directory; the production VM code is unchanged.

## Final qualified source and actual target result

The complete system and guest gate passed from frozen local source
`4c7394abdb2cee3dfebbc7969d29fc741fac38a6`, tree
`28d9de38fdd47cd2734171992d9069e7205effbe`:

```sh
python3 tests/foundation_vma_capacity_host.py --output build/f07_capacity_host_qualified
python3 scripts/build.py --output-dir build/f07_system_qualified --vma-anonymous-capacity 512 --vma-other-capacity 1024
python3 tests/foundation_vma_capacity_guest.py --system build/f07_system_qualified --output build/f07_capacity_guest_qualified
```

The final host gate passed **24 stages**, adding the actual private FAT tool
compilation and two profile snapshot/cache regressions to the checks above.
Its complete recorded source set still matches the final qualified source;
the later marker correction only changes the guest verifier. The host report
retains its own source hashes and does not claim guest execution.

The target build used locked x86_64-elf GCC/G++ 16.2.0, Binutils 2.47.20260726,
NASM 3.02 and QEMU 11.1.3. System build ID: `81646bb01a37334b`; kernel ELF:
980,192 bytes. The system manifest SHA-256 is
`129ad842ed3e1161e9da1764a12dcd0c7008fb0453b3fb612c2ffa894cd9c050`;
the ISO SHA-256 is
`a8e9cac544b7fde7be91e4049f524e4b47aa89c2291cf35bdc5d5739b65c6932`.

All five actual guest checks passed: the live query matches the compiled SDK
and both kernel/SDK manifests; legacy/strict requests; cross-page read-only
copyout rejection, alias and pointer bounds; hidden/decommit/zeroed-recommit
state and W+X refusal; and the real 512-fragment boundary with rollback,
merge/split and recovery. The probe exited 0. The external supervisor resource
tuple returned exactly to `[129452, 3, 1]`. Kernel and installed SDK policy
headers are byte-identical. Target/QEMU work ended after this run.

[The public evidence freeze](../reports/f07_vma_capacity_20261129/README.md)
includes raw serial and selected profile headers, all host-stage logs, complete
source/artifact/system bindings, the original receipt hashes, both retained
failures and one flat manifest. Host paths in derived JSON/log exports are
explicitly parameterized; original outcomes and source/artifact digests are
unchanged. The glibc C helper was compile/layout checked, but a freshly rebuilt
glibc runtime guest is not claimed by this module's native mechanism gate.

Single-core syscall serialization and bounded metadata/physical budgets remain.
This change is not an SMP, arbitrary-file-mmap, runtime quota enlargement or full
libc/SDK release qualification. Final combined VM pages, continuation/pin,
fork/exec/COW, process/thread and grant gates belong to the actual integrated
system. Root owns shared state, remote PRs and merges; this module owner makes
only local commits and explicitly delegated isolated target runs.

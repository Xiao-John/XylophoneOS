# F01 conservative firmware memory map canonicalization

2026-11-29. Follow-up to #469; the original integration evidence stays frozen.

## Change and boundary

All three BIOS kernel loaders now run one shared real-mode canonicalizer before
marking the map complete or admitting the kernel destination. Firmware entries
are already translated to the ISA-independent memory kinds. The canonicalizer
uses 64-bit endpoints, splits overlaps, gives every nonusable kind precedence
over usable RAM, coalesces adjacent equal kinds and keeps sparse holes absent.
Malformed entries and input/output capacity overflow clear the published count
and complete flag and stop boot. The kernel allocator's strict input validation,
dense bank-relative page metadata, 64 GiB profile budget and DMA32 boundary are
unchanged.

The routine uses 1,536 bytes of temporary low memory, reused only after it
returns. It does not allocate descriptors for address holes. Metadata remains
two bitmaps plus one u32 reference per managed page, in explicitly reserved RAM;
inability to find that extent still publishes no free pages.

## Actual verification

- `python3 tests/firmware_memory_map_guest.py --source-commit 3c5ffdfa5fa48499618962b728dfd6a0d7e97cb8`
  passed 95 cases through real-mode QEMU execution of `memory_map.inc`, with
  NASM 3.02 and QEMU 11.1.3. Cases cover unsorted and duplicated entries, nested
  ACPI/reserved/bad overlays, sparse high RAM, 4 GiB carry, the highest u64
  endpoint, malformed/overflow rejection, 64-entry budgets and 80 deterministic
  randomized maps. Ten boot images each return the exact success marker and
  debug-exit status 33.
- `python3 tests/foundation_memory_host.py --sanitize` passed the production
  allocator and direct-map fixtures, including high-bank metadata scaling,
  metadata exhaustion, RAM holes, user references, DMA32, rollback and PTE
  permissions. This uses UndefinedBehaviorSanitizer, not guest execution.
- Frozen component evidence: `docs/reports/f01_firmware_map_20261129/`.

The fixture initially exposed only harness setup errors (NASM's required flat
binary relocation options, QEMU snapshot temporary directory and an unavailable
worktree Git mount); these were fixed before the recorded run. They are not
reported as kernel failures or silent passes.

## Whole-system integration

The ordinary system rebuilt from the public F01 production tree and passed
`foundation_memory_guest.py` at 1 GiB and 5 GiB with one bound ISO, build ID
`8670d82667bcfbcc`, source commit `a2a0609c494f4cd1faa8285c6c15d4242eac9761`.
The 5 GiB guest checked a page at physical 4 GiB; both profiles passed 23 display
checks and exact page/process/object recovery. The source and artifact identities
were checked before and after execution. See
`docs/reports/f01_memory_integration_20261129/` for the original serial reports,
system manifest and losslessly compressed pixel dumps. An earlier SDK worktree
mount preflight failure is retained separately and never counted as a guest run.

UEFI firmware normalization, arbitrary hardware firmware and SMP remain unrun.
F02/F03 add separate boot transport work; this module changes no user ABI.

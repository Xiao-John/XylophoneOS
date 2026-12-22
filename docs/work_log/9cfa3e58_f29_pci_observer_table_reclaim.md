# F29 reclaim empty PCI reset observer page tables

## Observed defect

The real F29 desktop/native-GCC/PCM guest reached correct sample consumption,
independent window ownership and client cleanup, but its exact final resource
check found one physical page missing. A short bounded localization reproduced
the difference with PCM start/play/stop alone; shared graphical clients restored
their baseline exactly. The cause was the kernel reset observer's PCI MMIO leaf
page table: the first mapping allocated it, while generic `unmap_page` removed
the leaf without reclaiming the now-empty shared kernel table.

## Fix

Added internal `unmap_pci_device_page` for the existing PCI aperture only.
After successful leaf removal it checks all 512 entries, retaining the table if
any observer/boot mapping or nonzero entry remains. For an empty table it clears
the shared directory entry, flushes active TLB/page-walk caches and releases the
allocator-owned leaf page. The enclosing shared kernel directory is retained.
Device reset observer close uses this operation; failed unmap still preserves
the existing quarantine record. No syscall, authority, device protocol or
general user mapping behavior changes.

The existing architecture is single-core without PCID. The current address
space is flushed before reuse, and inactive address spaces reload CR3 on switch.

## Focused validation

- `tests/pci_table_release_host.py` extracts the complete production function
  and exercises range/alignment refusal, failed unmap, an active neighboring
  observer, a nonzero hidden entry, last-observer reclamation and TLB flush
  before physical page reuse under ASan/UBSan: PASS.
- Existing production PCI reset-observer host fixture: all 13 scenarios PASS,
  including sound grant/reset/close, exact identity, active-device refusal and
  conservative quarantine failures.
- Locked target compiler built both changed kernel translation units with
  the production freestanding warning flags: PASS.
- Guest follow-up is the same original F29 combined run, pending the next
  combined image at this module publication. Its final source-bound result is
  recorded separately in the F29 graphical guest work log; the first failure
  and one-page localization remain preserved.

This fixes a renewable device resource lifetime exposed by the PCM module;
it also applies to network/block observers that use the same PCI aperture.

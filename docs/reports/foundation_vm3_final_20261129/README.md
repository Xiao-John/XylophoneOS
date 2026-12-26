# VM3 lifecycle acceptance

**Recorded status:** `passed`.

Two fork-OOM/exec rounds and cancellation of a large fork passed, with all four recorded baseline/restoration observations equal.

This package is a minimal semantic summary. Complete run records and the prior full candidate are retained privately; they are not included here or offered as a public download. The private-candidate digest in the root manifest is an integrity reference, not a retrieval link.

## Identity and scope

- Profile: `vm1_probe`.
- System build: `8e7905d80ae16ac1`.
- Source reference: `86537d8c9555dd1901fe2ca9056b9a2d1106696a`.

Result counts, failure causes and limits are in `report.json`. The manifest covers exactly this README and that summary. No new execution was performed while producing these files. The summary cannot replace review of the privately retained original run details.

## Limits

- separate COW2 parent-exit-before-child-write run
- threaded libc/pthread guest
- VM2 long sweep
- SMP
- physical hardware

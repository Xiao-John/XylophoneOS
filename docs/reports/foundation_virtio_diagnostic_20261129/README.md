# Pre-fix firmware queue diagnostic summary

**Recorded status:** `diagnostic_only`.

The captured pre-fix firmware queue occupied reserved RAM, with no observed outstanding buffers. This explained why that specific handoff did not collide with allocator-owned pages.

This package is a minimal semantic summary. Complete run records and the prior full candidate are retained privately; they are not included here or offered as a public download. The private-candidate digest in the root manifest is an integrity reference, not a retrieval link.

## Identity and scope

- Profile: `historical_bios_virtio_block_modern`.
- System build: `7c6b6207ce59db67`.
- An exact source commit was not recorded in this retained candidate; its historical build identity is kept without assigning the final source revision.
- Identity scope: Observed pre-fix guest identity only; no post-fix source qualification.

Result counts, failure causes and limits are in `report.json`. The manifest covers exactly this README and that summary. No new execution was performed while producing these files. The summary cannot replace review of the privately retained original run details.

## Limits

- Not a post-fix guest acceptance result.
- Not a general firmware DMA shutdown or IOMMU proof.
- Only the captured selected queue is described; no uncaptured buffer or queue is inferred safe.
- Allocator exclusion follows the observed E820 type 2 ranges; other firmware profiles need their own early isolation or reservation proof.

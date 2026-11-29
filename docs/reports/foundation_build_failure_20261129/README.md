# ATA conditional-build failure

**Recorded status:** `failed`.

Virtio-only bootstrap callback was compiled with no call site in the default ATA profile; -Werror=unused-function correctly rejected it.

This package is a minimal semantic summary. Complete run records and the prior full candidate are retained privately; they are not included here or offered as a public download. The private-candidate digest in the root manifest is an integrity reference, not a retrieval link.

## Identity and scope

- Profile: `historical_ata_compilation`.
- Source reference: `5de2b563ffba8dada129e797e3ef4dbccd584c53`.

Result counts, failure causes and limits are in `report.json`. The manifest covers exactly this README and that summary. No new execution was performed while producing these files. The summary cannot replace review of the privately retained original run details.

## Limits

- a completed system image from this attempt
- guest execution from this attempt

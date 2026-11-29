# Native process, thread and FD capacity acceptance

**Recorded status:** `passed`.

Native capacity guest passed concurrent process/thread use, 48 independent files, high-FD alias/exhaustion/reuse checks and exact task/thread reservation recovery.

This package is a minimal semantic summary. Complete run records and the prior full candidate are retained privately; they are not included here or offered as a public download. The private-candidate digest in the root manifest is an integrity reference, not a retrieval link.

## Identity and scope

- Profile: `native_capacity_supervisor`.
- System build: `12f5f0b712e06c3c`.
- Source reference: `86537d8c9555dd1901fe2ca9056b9a2d1106696a`.

Result counts, failure causes and limits are in `report.json`. The manifest covers exactly this README and that summary. No new execution was performed while producing these files. The summary cannot replace review of the privately retained original run details.

## Limits

- expanded_glibc_pthread_guest
- SMP
- long_term_stress
- physical_hardware

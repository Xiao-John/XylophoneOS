# Scoped foundation host evidence

**Recorded status:** `passed_with_declared_scope_limits`.

22 host evidence groups retain distinct input scopes, repeated instrumentation and historical failures; none is a new guest execution.

This package is a minimal semantic summary. Complete run records and the prior full candidate are retained privately; they are not included here or offered as a public download. The private-candidate digest in the root manifest is an integrity reference, not a retrieval link.

## Identity and scope

- Profile: `host_component_evidence_with_scoped_historical_bindings`.
- Reference build at source-freeze review: `cc450929958930c8`.
- Source reference: `86537d8c9555dd1901fe2ca9056b9a2d1106696a`.
- Identity scope: Reference source freeze only; individual host groups retain their stated historical input scopes.

Result counts, failure causes and limits are in `report.json`. The manifest covers exactly this README and that summary. No new execution was performed while producing these files. The summary cannot replace review of the privately retained original run details.

## Limits

- new guest execution by host evidence export
- complete transitive historical input closure
- dynamic completion allocation from fixed grant/wait fixtures
- LeakSanitizer
- SMP
- physical hardware
- long-term stress
- full SDK/release rebuild from cache checks

The 22 host groups comprise 19 adopted groups with explicit input/scope limits and three historical groups. They are not 22 new executions or guest passes. The initial PCI sanitizer attempt remains failed; its separate ASan+UBSan rerun does not claim LeakSanitizer coverage.

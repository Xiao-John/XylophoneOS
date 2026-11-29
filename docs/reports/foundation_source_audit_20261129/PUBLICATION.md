# Publication notes for the frozen source audit

This directory publishes the read-only audit described in [README.md](README.md).
It audits Git commit `259b4b962ba48e509e72332fe1e74bb4520ec1c8`, against public
main `de159d25f28235011c002fcd040b34cdc173ed52`. Its evidence set is fixed by those
Git trees. New combined target, memory or VM reports created after that freeze
are outside this audit, even when present beside this directory.

All 18 original indexed audit files are copied without any byte change.
[publication.json](publication.json) preserves the original bundle manifest
digest and per-file original/public digest and byte mapping. No machine prefix
or path was changed. The original repository-wide checker results remain
`failed` with the exact same 19 historical format findings in 12 directories;
all current-round evidence and selected source-retention checks remain as
recorded. No report outcome or source identity was rebound during publication.

The public flat [manifest.json](manifest.json) indexes every other file here,
including the local Git attributes, these publication notes, the provenance
ledger and [public_paths_report.json](public_paths_report.json). Scoped attributes
preserve log and unified-diff whitespace without altering their bytes. The
public-path report is an explicit-file **worktree** scan because this publication
was prepared without staging or committing. The publication owner must still
scan the actual index/commit before remote publication.

## Reproduce from a published checkout

The audit scripts retain their original layout assumptions. Copy this directory
to a fresh directory one level below `build/`, then run them from the repository
root with the recorded Git objects available:

```sh
mkdir -p build/audit_final_replay
cp -R docs/reports/foundation_source_audit_20261129/. build/audit_final_replay/
python3 build/audit_final_replay/audit_frozen_evidence.py
python3 build/audit_final_replay/audit_source_retention.py
python3 build/audit_final_replay/audit_frozen_docs.py
```

The scripts use immutable Git-backed paths to exclude concurrent report and
work-log additions. The original clean-checkout link/ABI reports are retained
and must agree with the immutable-tree rerun. They write replay results only
inside the selected `build/` directory. Runtime tests and QEMU are not started.

The qualification boundaries in the original audit remain in force: evidence
integrity and source retention do not transfer standalone guest qualifications
to the combined tree. The later combined runtime results need their own audit.

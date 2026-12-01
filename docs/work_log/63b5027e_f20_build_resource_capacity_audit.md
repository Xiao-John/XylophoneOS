# 63b5027e · F20 build resource capacity audit

## Scope

Baseline `78c772ad`. Add a read-only host audit for the system and its exported
native SDK, with optional independent threading and static glibc SDK inputs.
The first F20 wave needs to identify profile drift before using runtime samples
as capacity evidence. This work uses the version 1 `resource_capacity` entries
emitted by the existing builders and the artifact declarations those builders
already record. No ABI, runtime data collection, or builder changes.

```sh
python3 scripts/resource_capacity_audit.py \
  --system build/manifest.json --native-sdk build/sdk/manifest.json \
  --threading-sdk "$XOS_THREADING_SDK/manifest.json" \
  --glibc-sdk "$XOS_GLIBC_SDK/manifest.json"
```

Both independent SDK flags are optional. The audit reports field-by-field
declared ceilings and SDK pipe limits, decoded manifest SHA-256s, and the
system-to-native identity, size, manifest digest, and profile-header bindings.
Independent SDKs compare the profile hash reported for their installed header
with the system's generated profile hash. The audit verifies the native
manifest bytes against the system record. The profile-header comparisons are
between records. The input manifests must come from an appropriate source.

Exit 0 means the build records supplied for this audit agree. Exit 1 means a
declaration or binding disagrees. Exit 2 means invalid input or incomplete
records, such as missing fields, invalid counts, or unsupported policy
versions. Optional SDKs omitted from the command are listed explicitly.
Pipe limits are SDK declarations. System-side pipe capacity, remaining
capacity, runtime peaks, and workload/resource failures remain unobserved.
Ceilings are never substituted for a live measurement.

## Verified

- `PYTHONDONTWRITEBYTECODE=1 python3 tests/resource_capacity_audit_test.py -v`
  passes 8 host checks with Python 3.12.15. Fixtures use the capacity-policy and
  profile-header generators used by production build entry points. Scenarios
  cover the default and extended configurations, optional SDKs, field and
  profile drift, equal-policy native manifest substitution, missing and
  invalid declarations, schema version, incorrect SDK role, interrupted glibc
  build status, and ambiguous JSON.
- Read the existing compressed manifests from the
  [F01–F09 H3 evidence](../reports/foundation_combined_20261129/README.md).
  The extended ATA system `8619656f7f2d1091`, its native SDK and the matching
  GNU SDK returned `consistent`. The default VM probe `bea924f488e8396d` and
  its native SDK also returned `consistent` with the GNU input omitted.
  Pairing that default system with the extended GNU SDK returned
  `mismatch`, identifying seven FD/Files/VMA declarations and the generated
  profile-header digest. These are new host audits of existing evidence.
- The fixtures used new external temporary directories. The frozen gzip
  inputs used 380,312 bytes before deletion. The sparse source worktree stayed
  below 1 MiB and used no containers. No system or SDK was rebuilt. No guest
  or ECS run was performed. The threading SDK CLI path was exercised with
  production-generated fixture values, without a fresh threading build.

Next use this audit on actual inputs to F20 mixed-load tests and pair the result
with read-only runtime samples from the exact booted build.

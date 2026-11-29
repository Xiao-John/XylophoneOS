# F07 integration with F05 and F06

This directory qualifies the integrated host source at local commit
`b13e07ae3891fb3f53c97730df38cb71137fe833`, tree
`8dd186fb923e85793601b912ea1736358658c45b`. Its base is F06's thread
page-table reclaim fix `0298e2b1`, which includes F05's caller-scoped
limits query and the explicit 128-thread arena.

The VMA host runner passed all 24 stages: four compiled policies, 192,000
model operations in ordinary and ASan/UBSan variants, real COW output,
page-table lifecycle, profile validation and FAT snapshot cache checks.
The task host runner passed all 12 checks with ASan/UBSan, including limits
query compatibility, process exhaustion and reuse, complete task lists,
allocation failure rollback, the 128-thread arena and VMA collision denial.
The real PTE fixture now uses one process VMA map for capacity output and
worker teardown, and retains the F06 test of PT/PD/PDPT recovery while live
sibling, image, anonymous and COW mappings remain intact.

No target system, QEMU guest or GNU runtime was built on this integration
source. The earlier F07 guest report remains frozen and applies to its
recorded original source, not to this integration tree. LeakSanitizer was
disabled as stated by the original runners.

All files are indexed by the flat `manifest.json`. The original build
receipts remain at the relative paths in `original_hashes.json`; their
source hashes, test outcomes and counts are unchanged. Private checkout
and temporary paths were parameterized. The transformation ledger records
original and public bytes; it is not a second integrity root. Git's commit
tree binds this published directory.

Reproduce in fresh output directories using the two commands in
`integration.json`. Final combined target qualification is still required.

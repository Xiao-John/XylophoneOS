# F08 and VMA resource profile integration

Local source `e04471bcd1d57ee39c38df2347655f451328df88`, tree
`58cc2fa096ea4c349b0f0517e6a65b730d4205ec`, passed 29 mixed-profile
host checks and three descriptor query profiles. The F08-only diff starts
at the prepared F07 head `657ba0d0d992ecf055865a67ad97b774ca82edb4`.

The mixed profile selects FD512, anonymous VMA512 and other VMA1024.
The real ordinary native SDK builder staged matching headers and stopped
at its first assembler invocation; it did not compile a target system.
The production GNU runtime profile staging function verifies the SDK
manifest against its installed header. Both GNU and native PIC/terminal
private headers retain every selected budget. Production getrlimit and
getdtablesize implementations and the real VMA interval/model fixture
were compiled against this policy and executed; the VMA fixture also
passed ASan/UBSan. Four compiler macro override negative controls,
missing policy/header and metadata/header mismatch controls, and all
three public builders' invalid CLI profiles were rejected. The separate
FD query runner passed 32, 256 and 512 descriptor profiles.

Review found and fixed two integration-specific propagation gaps: a
GNU rebuild formerly restored only the FD budget, and native PIC source
headers could replace the selected SDK profile with source defaults.
The shared generator is now included in both build-input receipts.
SDKs without a complete FD/VMA profile need rebuilding; the builders
fail instead of inferring a default configuration.

No GNU library, target system or guest was built by these host checks.
Earlier standalone module guest qualifications keep their original
source binding and are not inherited by this integration tree.
LeakSanitizer was disabled; no leak-sanitizer qualification is claimed.

`manifest.json` is the flat directory index. Public receipts and compiler
logs parameterize private host paths, with original-to-public transforms
in `original_hashes.json`; source hashes and observed results are
unchanged. The policy headers and success logs preserve their bytes.
Reproduction commands and exact source identities are in `integration.json`.

# F28 network foundation: minimal result summary

The final native system **`b113fc820475f878` passed four guest checks**. The
recorded system sources/artifacts, matching SDK, fixture and runner were
verified before and after execution. The successful run's
`system_test_source_deltas` is empty.

| Check | Result |
|---|---|
| Retained readiness pages | Four grants/eight mappings stayed charged across reconnects; the next bind was refused, another tree progressed, and holder exit restored the baseline. |
| Inherited tree quotas | Four children with narrower domains shared one ancestor's four sessions/eight connections. The fifth child was refused; another tree progressed; exit/wait restored the baseline. |
| Concurrent link recovery | Two independent roots survived one link down/up cycle by explicitly reconnecting and reopening at epoch 4 after epoch 1; both exchanged new data. |
| Service stop | Normal stop/reset/wait restored free pages, tasks, completion records and all observed IPC object/mapping/backing-page counts exactly. |

The `[free_pages, tasks, completions]` samples were `[129470, 2, 0]` before
service start, `[129169, 3, 1]` with only the service running, and
`[129470, 2, 0]` after final stop. These are samples, not peak measurements.

`result_summary.json` contains only artifact hashes, counters and outcomes.
Raw serial logs, packet captures, full build manifests and original command
logs remain local and are not published in this PR. `SHA256SUMS` covers these
two summary files.

The native fixture, SDK builder and bounded four-case runner are in
`tests/fixtures/network/f28_network_probe.cpp`,
`scripts/build_f28_network_probe.py` and `tests/f28_network_guest.py`.
They retain the strict source/artifact checks needed for reproduction.

The first attempt exposed a fixture notification/exit race, fixed by waiting
for parent consumption. The next attempt exposed the disabled native ARP
queue; the production correction is PR #590. The final rebuilt system passed
the same four checks. Production host results were 41 actual lwIP/core cases,
two service-loop cases and 21 DHCP/ACD cases, with separate focused
ASan/UBSan readiness-retention coverage.

This result covers the fixed native profile. The separately recorded glibc
bridge and IPv4/IPv6 packet-level host results are not relabeled as additional
GNU libc or IPv6 guest runs. Physical NICs, automatic PCI identity rebinding
and long-duration stress are outside this qualification.

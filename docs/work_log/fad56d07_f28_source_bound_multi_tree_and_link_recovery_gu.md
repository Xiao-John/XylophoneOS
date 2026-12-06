# F28 source-bound multi-tree and link recovery guest

The fixed native network foundation has completed the intended concurrency,
TCP/UDP, measurable dual-stack, inherited-tree isolation and link recovery
work. The final system `b113fc820475f878` passed the original four bounded
guest checks; its [minimal result summary](../reports/f28_network_20261206/README.md)
records counters and artifact hashes. Raw logs, packet captures and full
build manifests remain local and are not part of this PR.

## Delivered modules

The independent functional PRs are connect concurrency #557, connected UDP
#566, dual-stack endpoints #574, authenticated tree quotas #578, static link
and readiness-page retirement #586, and concurrent ARP queueing #590.
Common dependencies remain separate: endpoint budget authentication #576,
ordinary application root budgets #579, grant reference observation #584,
and PCI observer page-table reclamation #583. This work merges no PR.

## Actual outcomes

- Four retained grants/eight mappings keep their original tree charge across
  reconnects. The fifth bind is denied, another tree progresses, and holder
  exit restores all observed resources.
- Four child processes establish narrower domains but still share their
  original root's four-session/eight-connection ceiling. The fifth is denied,
  another root progresses, and child kill/parent wait/exit restore baseline.
- Two independent roots observe retirement during one link down/up cycle,
  authenticate new sessions and exchange new data at epoch 4 after epoch 1.
- Service stop/reset/wait restores `[free_pages,tasks,completions]` from the
  running-service baseline `[129169,3,1]` to the pre-service `[129470,2,0]`,
  with all observed IPC object/mapping/backing-page counts restored as well.

The successful run's `system_test_source_deltas={}` confirms that all recorded
system, SDK, fixture and runner sources match. Final production host results
are 41 actual lwIP/core cases, two service-loop cases and 21 DHCP/ACD cases.
Readiness retention has focused ASan/UBSan coverage. No additional runtime
tests were run after those outcomes were complete.

## Corrections found within that same bounded run

The first attempt exposed a fixture race: the denied child exited before its
parent consumed its notification. It now waits for the parent's channel close
after consumption. A later attempt exposed a production ARP omission: the
native profile sized a finite queue but left `ARP_QUEUEING` disabled. PR #590
enabled it and added one actual-stack regression; the rebuilt final guest
then passed both concurrent recovery clients.

This final module contains the native probe, reproducible SDK builder, guest
runner, readiness lifetime contract clarification and minimal result summary.
The build output guard reuses the coordinated module's safe external marker
support, rejecting source overlap, unmarked nonempty output and symlink
targets. It does not publish an OS image, SDK or build intermediate.

The guest qualification uses native interfaces. Earlier glibc bridge and
IPv4/IPv6 TCP/UDP host results retain their own scope. No new GNU libc/IPv6
guest matrix, physical hardware, automatic PCI hotplug identity rebinding,
SLAAC/DHCPv6 or general server-side socket interface is claimed.

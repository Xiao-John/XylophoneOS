# F28 static link recovery and retained readiness pages

## Problem

The static native profile stopped on a physical link loss. Also, local release
of the readiness owner after session close left a retained client holder alive
without its original tree charge. Repeated reconnects could consume the global
grant pool despite the session quotas.

## Change

Keep the service/controller alive, retire application epochs and all old packet
queues, and run real IPv4 ACD plus IPv6 DAD after link-up. New application
traffic starts only after the checks finish. Conflict stays closed. Add the
explicit, read-only Net2 op22 snapshot and strict native SDK decoding; old
servers and DHCP builds report unsupported.

Move readiness storage from IPC-session slots into a bounded twelve-page pool.
Each active or retired page remains charged to every original ancestor domain
(four per domain). Invalid old pages remain mapped safely. The authenticated
grant-reference query must prove only our owner/mapping remains, and actual
local release must succeed, before reusing the slot or returning quota. Query
failure, external mapping and busy release preserve the charge. Kernels lacking
the query disable optional pages and retain ordinary bounded RPC waiting.

## Verification

- `tests/net_service_host.py`: 40 actual pinned-lwIP/core scenarios and two
  production-loop scenarios passed, including static down/up, real ACD/DAD,
  late old ARP, fresh UDP progress and address conflict denial. Production loop
  and both service entry profiles compile with strict freestanding warnings.
- `tests/net_dhcp_stack_host.py`: all 21 actual DHCP/ACD scenarios passed.
  The PCB-pressure fixture now fills the actual configured pool rather than
  assuming the former twelve-PCB capacity.
- `ASAN_OPTIONS=detect_leaks=0 tests/network_readiness_retirement_host.py`:
  production pool policy passed ancestor retention, unrelated-tree progress,
  independent mapping retention, busy release and final-reference reclamation
  with AddressSanitizer/UndefinedBehaviorSanitizer. LeakSanitizer is disabled
  because this executor does not support its ptrace operation.

These are host results, not a guest claim. A separate minimal stage guest will
bind the matching image/SDK and exercise actual multi-tree, retained grant,
QMP link and exit cleanup. Dependencies are the F28 network capacity module
and the separately published grant-reference query. PCI hotplug/automatic
identity rebinding and physical NIC qualification remain separate contracts.

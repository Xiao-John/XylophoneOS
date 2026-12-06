# F25 mixed readiness scan progress

## Change

Base: `762a21e` (main). The production glibc Net2 poll bridge already scanned
all descriptors without waiting before querying sockets. However, a socket
reply that stalled after that scan could consume the entire caller deadline;
an infinite poll could wait for the 30-second transport limit. Pipe data,
freed write capacity, EOF and FD replacement arriving meanwhile were hidden
until that wait ended.

Each blocking pass now shares one absolute scan deadline, limited to the
existing 1 ms polling tick and the original caller deadline. When that slice
is consumed, poll immediately rescans every source. If queries finish sooner,
only the remainder of that tick is slept. The outstanding read-only query keeps
its original identity and transport deadline; slices do not retransmit it.
Acquired open descriptions remain leased until return, with existing identity
checks before and after observation. No public ABI, wire layout, error value,
newlib dependency or cancellation interface changes.

Files: `src/ports/glibc/sysdeps/xos/xos_net2_socket.c`, its existing
`tests/fixtures/glibc_net2/socket_host.c` fixture, and the Net2/F25 contracts.

## Focused verification

The actual production C bridge is compiled with GCC 14.2.0, C11,
`-Wall -Wextra -Werror`; Python 3.12.16 runs the fixture. Temporary binaries
and JSON receipts were kept in an external output directory via `TMPDIR`.

```sh
python3 tests/glibc_net2_socket_host.py
ASAN_OPTIONS=detect_leaks=0 python3 tests/glibc_net2_socket_host.py --sanitize
```

Both passed. Six added scenarios cover delayed pipe read readiness with a
finite wait; the same during an infinite wait plus exactly-once consumption
of the retained socket reply; delayed pipe write capacity; EOF; FD replacement
while a socket query is pending; and expiry at the original finite deadline.
They check that leases are released and pending queries are not replayed.
Existing immediate freshness, contention, late-reply, malformed-response,
service failure and cleanup scenarios also remain in this same fixture.

A negative control compiled the baseline production source against the updated
fixture: it failed the first delayed-pipe assertion, because observation was
postponed until the full caller deadline. The initial new test incorrectly
expected capability negotiation to remain pending after connect; connect has
already negotiated capabilities. The fixture assertion was corrected to check
the one pending readiness request. No production behavior was weakened.

ASan/UBSan passed with leak detection disabled. Guest, SMP, scheduler latency
and broad system qualification were not run; no rebuilt SDK/image is claimed.
The bounded deadline is a limit on requested blocking time, not a wall-clock
or real-time guarantee under scheduling delays.

## Remaining F25 work

This closes the stalled-socket starvation gap for the existing descriptor
adapter. IPC, timer and device registration, explicit wait cancellation,
terminal arbitration across those adapters and combined guest qualification
remain separate modules. New code retains the existing Apache-2.0 declaration;
there are no new third-party dependencies. Global state is left for the merger,
as required by the current `state.md`/`STATE_L.md` discipline.

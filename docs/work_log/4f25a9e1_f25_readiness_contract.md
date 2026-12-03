# F25 readiness contract: design boundary

Baseline `e98110f`. The first F25 module specifies mixed readiness, identity,
publication, cancellation, deadlines, backpressure and recovery boundaries.
It reconciles the existing IPC wait set, Net2/pipe poll, libc timers and IRQ
contracts without allocating an ABI or changing runtime behavior. See
[the contract](../contracts/unified_readiness_f25.md).

F25 remains open: adapters and implementation have not been delivered, and
host, guest, SMP and performance acceptance are NOT_RUN. Existing results are
not requalified. This is independent of the pending F24 contract; SMP validation
depends on the eventual F24 implementation, not on that documentation alone.

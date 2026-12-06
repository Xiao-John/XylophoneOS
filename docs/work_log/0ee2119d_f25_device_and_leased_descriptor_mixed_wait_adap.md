# F25 device and leased descriptor mixed wait adapters

## Scope and delivered behavior

Parent `7a408dd` is PR #581 (retained application notifications). This slice
adds real sys112 device IRQ observation/explicit ACK and glibc descriptor leases
to the same SDK context. It adds no kernel/wire operation or protocol field and
does not touch the in-flight authenticated IPC budget protocol. The only Net2
bridge addition is a private nonblocking observation helper over its existing
pipe/page implementation.

The context binds non-reused device tokens, acknowledged sequence and observed
generation. IRQ readiness does not ACK; `acknowledge_device_irq` accepts only
the last successfully delivered sequence, after the owning consumer clears the
device cause. Error/retry does not advance its cursor. Revocation stays bound to
the old source. A descriptor binds its numeric FD to a retained actual open
description; every probe rechecks before and after, latches invalidity and never
uses a replacement's readiness. Removal uses existing deferred poll-lease release.

Device/FD adapters cap the existing native wait at a one-millisecond absolute
probe boundary, the original caller deadline or an earlier timer. IRQ pending
state persists until ACK. IPC/notification/cancellation still wake the same
native set. Stale socket negatives and table contention are explicit unknown,
including at an unresolved finite deadline; other positive sources are not
delayed. Results identify the source and its existing error domain.

Implementation is in `mixed_wait.cpp`, the new glibc `mixed_wait_fd.cpp` and
`mixed_wait_fd.hpp`, plus the private Net2 description probe. glibc native archive
build sources include the new adapter; existing header export includes its
header. Contracts are `mixed_wait_native.md`, new `mixed_wait_adapters.md`, the
F25 implementation boundary and SDK guide. Matching C++ headers/archive rebuild
is required because context/result layouts grow; native syscall ABI is unchanged.

## Focused evidence

GCC/G++ 14.2.0 and Python 3.12.16; all outputs use an external root:

```sh
python3 tests/f25_mixed_wait_host.py --output "$XOS_F25_BUILD/core"
python3 tests/f25_mixed_wait_adapters_host.py --output "$XOS_F25_BUILD/device_fd_host"
python3 tests/glibc_net2_socket_host.py --output "$XOS_F25_BUILD/socket_description.json"
c++ -std=c++20 -ffreestanding -fno-exceptions -fno-rtti -Wall -Wextra -Werror \
  -I src/shared/include -I src/user/include -c src/user/sdk/mixed_wait.cpp \
  -o "$XOS_F25_BUILD/mixed_wait.o"
c++ -std=c++20 -ffreestanding -fno-exceptions -fno-rtti -Wall -Wextra -Werror \
  -I src/shared/include -idirafter src/user/include \
  -c src/ports/glibc/mixed_wait_fd.cpp -o "$XOS_F25_BUILD/mixed_wait_fd.o"
c++ -std=c++20 -ffreestanding -fno-exceptions -fno-rtti -Wall -Wextra -Werror \
  -I src/shared/include -idirafter src/user/include \
  -c tests/fixtures/f25_mixed_wait_probe.cpp -o "$XOS_F25_BUILD/mixed_wait_probe.o"
```

- Original production SDK fixture: **519 assertions passed**.
- New production adapter consumer: **394 assertions passed**, ten real
  modeled-kernel pipe tokens closed, with no leaked IPC handles or FD leases.
  It links actual `xos_file_runtime.c`, `xos_file_session.c`,
  `xos_net2_socket.c` and native SDK/adapters. Only kernel traps are injected.
  All five source kinds survive cancel and insufficient output; the consumer
  subsequently performs real libc read and native receive/reply/explicit ACK.
  The test enters from the actual pipe-creation syscall while libc owns its FD
  lock to check nonblocking acquire/current/release and unknown propagation.
- Actual Net2 bridge fixture passed, including direct private-description
  positive, equal-time unknown and post-entry fresh-negative checks without RPC.
- Production SDK, glibc adapter and native consumer object compilation passed.
  The consumer now includes an actual pipe producer/read path and cancellation
  while the descriptor remains attached. Public-path and staged diff checks passed.

Initial fixture integration failures were test assumptions: a nonexistent
symbol for unsupported process error, the existing atomic-write high bit in
the pipe token, final poll-lease close being deferred until an ordinary FD
operation, and spawn holding only its cwd lock rather than the FD-table lock.
The fixture now models those real boundaries directly; failed attempts are not
counted as passes. Source hashes and final stdout are in each external report.

No full SDK rebuild, guest run, physical IRQ, SMP or broad acceptance matrix was
run. The host consumer does not establish hardware or scheduler qualification.

## Remaining actual gaps

This delivers the supported Files/pipe/Net2-page + sys112 IRQ mixed-source API.
Legacy sys83 COM1, terminal readiness, POSIX timer/signal integration, arbitrary
DMA/completion queues and socket profiles without a readiness page remain
unsupported. No atomic event-driven kernel FD/device wait set was introduced;
the documented bounded probe profile is the implemented behavior. Shared-context
fork/exec reuse is forbidden, and the existing notification exclusive-consumer
rule still applies. Next work must select an actual unsupported consumer or
qualification gate rather than claiming these boundaries passed.

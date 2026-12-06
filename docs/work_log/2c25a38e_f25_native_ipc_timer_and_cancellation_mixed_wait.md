# F25 native IPC timer and cancellation mixed wait

## Delivery

Base: `571518d`, the F25 descriptor-progress PR #559. This module adds a callable
native SDK API instead of extending the earlier host-only model or poll fix.
`mixed_wait::context` registers authenticated IPC endpoint readiness and one-shot
monotonic timers, starts one identified wait, delivers bounded mixed event
batches, and supports explicit cancellation from another same-process thread.
Implementation and [contract](../contracts/mixed_wait_native.md) use existing
sys88 wait sets/notifications and sys46 clock; no public kernel ABI changes.

The private cancellation source wakes a genuinely blocked native wait. Endpoint
observation never consumes a call, and cancellation never disarms a timer or
consumes business notifications. One lock serializes terminal selection while
blocking waits remain outside it. Wait/registration generations do not reuse
slots; stale cancellation cannot affect a later wait. Capacity refusal returns
the required batch size without partial consumption. Partial initialization and
explicit close recover private handles; active waits must first be collected.

The new `mixed_wait.cpp` is in ordinary, threading and glibc native-support
archive source lists. Their existing xos-header export includes `mixed_wait.hpp`.
The small native pthread consumer in `tests/fixtures/f25_mixed_wait_probe.cpp`
uses real SDK calls for IPC receive/reply, a timer, and blocked cancellation.
No glibc network bridge or F28 code is changed.

## Focused checks

With GCC 14.2.0 and Python 3.12.16:

```sh
python3 tests/f25_mixed_wait_host.py --output "$XOS_F25_BUILD/host"
python3 tests/f25_mixed_wait_host.py --sanitize --output "$XOS_F25_BUILD/sanitized"
```

Both passed. The fixture links the actual SDK implementation and injects only
the native trap boundary. It covers 337 assertions across endpoint/timer delivery,
publication between check and arm, cancellation vs readiness/deadline, retained
business readiness, old wait IDs, closed registrations, one-shot timers,
insufficient output, denied receive rights, unsupported application notifications,
registration capacity, initialization rollback and handle recovery. The sanitizer
run uses ASan/UBSan with leak detection disabled.

The implementation and native consumer also compiled as C++20 objects with
`-Wall -Wextra -Werror -Wconversion -Wshadow -ffreestanding -fno-exceptions
-fno-rtti`, shared ABI includes and `-idirafter` user includes. This checks native
source compatibility; it is not an SDK link, target run or guest result.
Temporary objects and receipts are in an external output directory.

## Scope and handoff

This is a functioning IPC/timer/cancellation subset. FD and device adapters,
application notification delivery, generic registration across all F25 source
types, full rebuilt SDK/link, guest execution and SMP qualification remain open.
The host fixture exercises deterministic interleavings, not CPU parallelism or
the kernel's memory ordering. The next step is to rebuild a matching threaded
SDK, run the included native consumer, then add adapters with explicit source
ownership, freshness and consumption rules. Unsupported sources remain refused.

All added code is Apache-2.0. There are no new dependencies, newlib-private types,
wire fields, syscall allocations or changes to the global state snapshot.

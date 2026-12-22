# F25 retained application notification mixed wait

## Scope and result

Extends the native F25 implementation from parent `0da9970` (PR #571) with a
real application notification adapter. `context::add_notification` registers
the existing authenticated sys88 wait source. Both immediate and blocking
native returns retain consumed badge bits before terminal arbitration. The
bits survive cancellation, the original absolute deadline, output backpressure,
and later source close; successful whole-batch delivery clears them once.

The storage bound is one OR-coalesced `u64` slot per registered source, within
the existing seven-source limit. A notification whose buffered bits survive
close delivers those bits before reporting closed. Removal/context close
refuses to silently lose buffered data; `discard_notification` explicitly
abandons only those buffered bits. Borrowed handles stay caller-owned.

Code changes: `src/user/include/xos/mixed_wait.hpp`,
`src/user/sdk/mixed_wait.cpp`, the production-code host fixture and the native
pthread consumer. Contracts: `mixed_wait_native.md`, F25 implementation boundary
and `e04_loader_sdk.md`. Existing SDK archive/header export paths already include
the implementation. No syscall, wire field, error number or kernel ABI changes.
Matching C++ headers and archives must be rebuilt because context storage grows.

The consuming registration requires an exclusive logical consumer. Distinct
handle aliases cannot be detected through the existing ABI; callers must not
attach aliases or concurrently consume the same notification elsewhere. Kernel
wait-set results already OR-coalesce notification badges. Endpoint readiness
still does not receive business messages; timers remain armed until delivery.

## Evidence

Commands use an external output root:

```sh
python3 tests/f25_mixed_wait_host.py --output "$XOS_F25_BUILD/notification_host"
c++ -std=c++20 -ffreestanding -fno-exceptions -fno-rtti -Wall -Wextra -Werror \
  -I src/shared/include -I src/user/include -c src/user/sdk/mixed_wait.cpp \
  -o "$XOS_F25_BUILD/mixed_wait.o"
c++ -std=c++20 -ffreestanding -fno-exceptions -fno-rtti -Wall -Wextra -Werror \
  -I src/shared/include -idirafter src/user/include \
  -c tests/fixtures/f25_mixed_wait_probe.cpp -o "$XOS_F25_BUILD/mixed_wait_probe.o"
```

Host production-code test: **519 assertions passed**, GCC 14.2.0, Python
3.12.16. It checks a notification published at the blocking boundary racing
cancel, coalescence with subsequent bits, no redelivery after collection,
short-output retention, close after consumed data, expiry at the original
deadline, explicit discard, admission rights and cleanup. The runner records
source hashes and output in its external `report.json`. Implementation and
native consumer freestanding object compilation passed. Public-path and staged
whitespace checks passed before commit.

The real consumer now uses a thread to signal an authenticated application
notification and verifies its badge batch, then exercises notification plus
timer output backpressure before the existing blocked-cancel example. Native
consumer execution and full SDK/guest/SMP qualification were not run here.

## Next slice

Implement FD/open-description leases and device IRQ observation through their
existing interfaces, preserving source identity and leaving ACK/device protocol
with the owning consumer. Those adapters are not claimed by this notification
commit. Do not treat host syscall injection as real kernel or guest execution.

# F25 terminal descriptor mixed wait and pending reply ownership

## Scope and baseline

Baseline: PR #591, `1fe709765b21cb0c78b2ac88226a959a2f659e34` on
`codex/f25-terminal-mixed-wait`. This slice connects the authenticated terminal
application session to the existing native mixed-wait descriptor adapter. The
production UART worker already uses the preceding sys83 mixed-wait adapter.

No syscall, terminal operation, wire layout, reserved field, error number or
authority is allocated. Terminal-v2 operation15 remains a read-only query.
Native C++ `client` and `context` grow local state; callers and matching SDK
archives must be rebuilt together. Existing header export and glibc native
support build lists already include all changed production files.

## Delivered behavior

- `add_descriptor` retains an actual terminal open-description lease for
  `POLLIN`. Admission sends no request; `POLLOUT` is explicitly unsupported.
  Numeric FD close/reuse is checked before and after each observation, with
  persistent `POLLNVAL` for retired registrations.
- `terminal::probe_readable` tries raw send/receive using operation15 and a
  zero service deadline. A full send does not advance the wire sequence. An
  accepted query retains exactly one pending sequence until its matching,
  validated response arrives.
- The glibc bridge publishes a local query epoch before attempting send. Each
  wait snapshots the epoch, so a delayed old reply cannot become fresh empty
  evidence even within the same clock tick. Aliases each observe a fresh reply
  once; subsequent scans refresh it. A probe performs at most one send and two
  receives, with no blocking channel wait.
- Lock contention, full queues and delayed replies remain unknown `-EAGAIN`;
  unrelated ready sources progress. The original mixed-wait absolute deadline
  and bounded probe interval remain intact.
- Cancel, expiry, short output, removal and context close do not consume input
  or close/replay the accepted query. `settle_readiness` orders the response
  channel before ordinary read/write/mode operations. Fork preparation and exec
  descriptor capture drain the exact reply under their original absolute
  deadline before deriving/exporting channels and next sequence. Barrier
  timeout preserves the query for retry. Final terminal-owner close remains
  the explicit teardown of the session and pending reply.
- Transport loss or malformed/wrong-sequence reply fails closed without silent
  reconnect or replay. The original FD lease identity remains authoritative.

Production changes are the native mixed-wait/client headers and implementations,
glibc `mixed_wait_fd.cpp`, `terminal_support.cpp` and private C declarations.
Contracts are updated in `mixed_wait_adapters.md`, `mixed_wait_native.md`,
`glibc_terminal_v1.md` and `e04_loader_sdk.md`.

The existing native pthread consumer adds `--terminal`: the authenticated tty
launcher supplies FD0, cancellation runs with it registered, and after
`F25_TERMINAL_WAIT_READY` the harness supplies `T`. The consumer waits for POLLIN
before reading that byte normally; a timer bounds input waiting. This path is
target-compiled here, not guest-qualified.

## Direct checks and evidence

Host tools: GCC/G++ 14.2.0 and Python 3.12.16. Target compiler: audited preview SDK
`x86_64-elf-g++ (GCC) 16.2.0`, with that SDK's glibc/compiler headers and matching
source `xos/` headers. External outputs total approximately 5 MiB. No shared
system build or guest lease was used.

```sh
python3 tests/f25_terminal_fd_host.py --output "$XOS_F25_OUT/terminal_final"
python3 tests/glibc_terminal_host.py --output "$XOS_F25_OUT/legacy_terminal_final"
python3 tests/f25_mixed_wait_host.py --output "$XOS_F25_OUT/core_final"
python3 tests/f25_mixed_wait_adapters_host.py --output "$XOS_F25_OUT/adapter_final"
```

The new fixture links actual mixed wait, FD leases/runtime/session/Net2, terminal
bridge and native client. Only kernel traps and the terminal peer are injected.
Eight cases pass, totaling **675 assertions**: cancellation with delayed replies
and output refusal; pending-query timeout and ordinary I/O ordering; finite
fork/exec barriers; aliases/FD retirement; actual terminal-lock contention;
malformed reply; transport death; request-queue backpressure. Existing terminal
host **32 groups**, mixed core **519 assertions** and device/FD adapter **394
assertions** pass. Reports bind source hashes; terminal runners also verify
source snapshots after execution.

The external `terminal_final/report.json` SHA-256 is
`8aa6824c0db2e2adde7c2b2c91e79eb2c4b48834330fe610451227366a67d96d`;
`legacy_terminal_final/report.json` is
`24bda80209000baabcf1487c72fa1d249cac419ad571ce9ab4c717f983503368`.

Five target objects compile with warnings as errors: mixed wait, its glibc FD
adapter, terminal bridge, native terminal client and the native consumer.
Reproduction inside the preview SDK shell, with output outside the source tree:

```sh
mkdir -p "$XOS_F25_OUT/target/include" "$XOS_F25_OUT/target/objects"
cp -R src/shared/include/xos "$XOS_F25_OUT/target/include/"
cp -R src/user/include/xos "$XOS_F25_OUT/target/include/"
for xos_unit in src/user/sdk/mixed_wait.cpp src/ports/glibc/mixed_wait_fd.cpp \
  src/ports/glibc/terminal_support.cpp src/user/sdk/terminal_client.cpp \
  tests/fixtures/f25_mixed_wait_probe.cpp; do
  x86_64-elf-g++ --sysroot="$XOS_SDK" -std=gnu++20 -O2 -g -mno-red-zone \
    -fno-pie -ffreestanding -fno-builtin -fno-exceptions -fno-rtti \
    -fno-threadsafe-statics -fno-use-cxa-atexit -fno-stack-protector \
    -ftls-model=local-exec -ffunction-sections -fdata-sections -fvisibility=hidden \
    -nostdinc -nostdinc++ -I "$XOS_F25_OUT/target/include" \
    -isystem "$XOS_SDK/usr/include" -isystem "$XOS_SDK/usr/lib/compiler-include" \
    -Wall -Wextra -Werror -c "$xos_unit" \
    -o "$XOS_F25_OUT/target/objects/${xos_unit##*/}.o" || exit
done
```

The first new fixture compile needed an explicit `channel_io.hpp` include;
after adding it all checks above passed. No sanitizer matrix, full matching
SDK/archive rebuild, guest run or SMP qualification was added. Public-path
staging is `PUBLIC_READY` for all 16 changed files; staged whitespace check passes.

## Boundary and handoff

The current read-side descriptor/IPC/timer/notification/device/cancel adapters
are callable and linked to native consumers. Terminal output readiness,
unsupported console/socket profiles, arbitrary DMA/completion queues and
cross-process contexts remain outside this adapter. This does not expand old
libc select/poll or add a fully event-driven kernel FD/device wait set. The
terminal session remains single-owner and serialized.

When the coordinated guest build is available, rebuild matching native support
and run the existing `--terminal` consumer through the authenticated tty launcher.
Host trap injection and standalone target objects are not a guest or scheduling
proof. Publish this slice independently of unrelated storage/toolchain work.

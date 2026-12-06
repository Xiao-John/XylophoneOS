# F25 terminal UART mixed wait lifecycle

## Delivered scope

Parent `21d3202` is PR #589. This slice adds the existing sys83 COM1 IRQ event
to native mixed wait and converts the actual terminal receive worker to use it.
There are no new syscalls, wire operations, PIO rights, terminal protocol fields
or error values. `add_irq_event` authenticates the borrowed token, returns the
real sequence without consuming it, and preserves the original process/thread
error domain. Retired tokens remain closed for the original registration.

The terminal worker publishes its wait ID under the same service lock that
checks stopping. Normal shutdown cancels the active wait, collects and joins
the worker, closes its private context, then closes the driver-owned IRQ.
Cancellation racing already-committed readiness is handled without starting a
new wait. If signaling cancellation fails, shutdown records failure and closes
the original IRQ token so its bounded probe retires instead of leaving an
infinite join. UART `service_irq` alone drains FIFO, disarms THRE and ACKs.

The native adapter retains the existing one-millisecond absolute probe profile;
it is not a new event-driven kernel IRQ wait-set source. Pending IRQ sequences
stay live until explicit driver ACK or owner teardown. Context cancellation,
output refusal and removal do not read FIFO or ACK.

Code: `mixed_wait.hpp/.cpp`, actual `services/terminal.cpp`, and a port-IO test
boundary in `drivers/uart_16550.cpp` (ordinary builds keep the original inb/outb).
The host fixture includes the real service and links the real SDK/driver; only
native kernel traps and port IO are injected. Existing user builds already link
the native SDK, so no new service archive or ABI registration is needed.
Contracts updated: native/adapters, terminal control and SDK guide.

## Focused evidence

```sh
python3 tests/f25_terminal_irq_host.py --output "$XOS_F25_BUILD/irq_host"
python3 tests/f25_mixed_wait_host.py --output "$XOS_F25_BUILD/core"
"$XOS_SDK_LAUNCHER" --workdir "$XOS_SOURCE_PARENT" /bin/bash -c \
  'cd /work/xylophoneos_f25; x86_64-elf-g++ -std=c++20 -ffreestanding \
   -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit \
   -mno-red-zone -mgeneral-regs-only -Wall -Wextra -Werror \
   -I src/shared/include -I src/user/include -c src/user/services/terminal.cpp \
   -o /work/build_f25_terminal/target/terminal.cpp.o'
```

The launcher maps the chosen source parent to `/work`; the target output is a
separate sibling directory. The same target compile was performed for
`mixed_wait.cpp` and `uart_16550.cpp`.

- **311 assertions passed** in the actual UART/terminal worker fixture: receive
  then cancel, IRQ publication racing cancel, stop before initial wait-ID
  publication, failed wake/token-retirement fallback, unauthorized admission,
  output backpressure, explicit ACK, preserved FIFO byte and source close.
- **519 assertions passed** in the existing production mixed-wait fixture.
- All three production objects compiled with the audited preview SDK's
  **x86_64-elf GCC 16.2.0**, without test hooks. Host fixture compiler GCC 14.2.0,
  Python 3.12.16. External reports retain source hashes and stdout.
- Public-path and staged whitespace checks passed before commit.

No full system build, IRQ guest execution or SMP qualification was run in this
slice; the shared system build remains coordinated separately. Host port-IO
injection is not hardware qualification.

## Next existing consumer gap

Terminal FD readiness still uses a serial synchronous `wait_readable` exchange.
Add a bounded nonblocking pending-query state in the actual terminal client /
glibc session, preserving its request identity, replies, ordinary I/O and
fork/exec ordering across mixed wait cancellation/timeout. Do not expand
unrequested POSIX signals or arbitrary completion types.

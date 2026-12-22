# All-module memory and display acceptance

One ordinary expanded system ISO, build `946b7bec8a279878`, passed both 1 GiB
and 5 GiB guests after all F01–F09 source changes were integrated. The actual
profile is FD512, anonymous VMA512 and other VMA1024. The source is
`259b4b962ba48e509e72332fe1e74bb4520ec1c8`; its tree and exact ISO/system
manifest digests are recorded in the root external bindings.

The 5 GiB guest allocated and checked a physical page at 4 GiB. Each guest
passed 23 real display checks and a byte-exact 1,920,000-byte framebuffer dump.
After the client and display service exited, physical pages, processes and
objects returned exactly to their original baseline. The 1 GiB profile reports
the expected skip for unavailable RAM above 4 GiB. Source and artifact checking
before and after the two runs passed: 2,524 source files and 328 system/SDK files.

Report, serial output, QEMU logs and version files are verbatim run outputs.
Framebuffers are losslessly gzip-compressed; `gzip -dc 1g_framebuffer.bin.gz`
and the corresponding 5g command recover the bytes named by the original
report. The manifest records both archive hashes and original pixel hashes.
No earlier component build was relabeled as this combined run.

```sh
XOS_QMP_TRANSPORT=pipe TMPDIR=/tmp python3 tests/foundation_memory_guest.py --system build/final_system_extended --output build/final_foundation_memory_guest
```

This gate uses QEMU 11.1.3 TCG, one CPU and the standard VGA path. Hardware,
SMP, alternate display backends and long-term stress remain unrun.

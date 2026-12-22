# H2 memory and display acceptance

The newly built ordinary expanded H2 ISO `b218acc64b144a0d` passed both 1 GiB
and 5 GiB guests. Its actual source is `2a620d80ec5d5b8241d4a6dc87b38f76a2f34234`.
The policy is FD512 / anonymous VMA512 / other VMA1024. This is a fresh run after
the F03 shared-window correction; the first candidate's earlier memory results
remain independently preserved in `foundation_memory_combined_20261129`.

The 5 GiB guest allocated and checked a physical page at 4 GiB. Both profiles
passed 23 real display checks, byte-exact 1,920,000-byte framebuffer dumps,
and exact physical-page/process/object restoration after client and service
exit. The 1 GiB profile correctly skipped RAM above 4 GiB. Before and after the
runs, all 2,524 source and 328 system/SDK artifact digests matched.

[The report](memory_report.json), serial output, QEMU diagnostics and version
files are verbatim. The original filenames inside the report gain `memory_`
here. Framebuffers additionally gain `.gz`; decompressing them recovers the
original pixel bytes. [memory_original_bindings.json](memory_original_bindings.json)
retains the complete original run manifest, its digest and each export's original
and public digest. The containing directory's sole manifest indexes these files.

```sh
XOS_QMP_TRANSPORT=pipe TMPDIR=/tmp python3 tests/foundation_memory_guest.py --system build/final_system_extended_v2 --output build/final_foundation_memory_guest_v2
```

Actual environment: QEMU 11.1.3 TCG, one CPU and standard VGA. This gate does not
cover hardware, SMP, alternate display backends or long-term stress.

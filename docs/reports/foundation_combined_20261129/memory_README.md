# H3 memory and display acceptance

The newly built ordinary expanded H3 ISO `8619656f7f2d1091` passed both 1 GiB
and 5 GiB guests. Its actual source is `49ba054a014c30dd3ad7bb54613c1275c5e83125`.
The policy is FD512 / anonymous VMA512 / other VMA1024. This fresh run includes
the native authenticated reply-wait repair. Earlier candidates retain their
own memory results and distinct execution identities.

The 5 GiB guest allocated and checked a physical page at 4 GiB. Both profiles
passed 23 real display checks and byte-exact 1,920,000-byte framebuffer dumps.
Client and service exit restored the exact physical-page/process/completion
baselines: `(260275, 3, 1)` at 1 GiB and `(1307763, 3, 1)` at 5 GiB. The smaller
profile correctly skipped RAM above 4 GiB. Before and after the runs, all
2,524 source and 328 system/SDK artifact digests matched.

[The report](memory_report.json), serial output, QEMU diagnostics and version
files are verbatim. Original filenames gain `memory_`; framebuffer files also
gain `.gz`, whose decompression recovers every original pixel byte.
[memory_original_bindings.json](memory_original_bindings.json) preserves the
complete original run inventory, its digest, and every original/public digest.
The containing directory's sole manifest indexes these files.

```sh
XOS_QMP_TRANSPORT=pipe TMPDIR=/tmp python3 tests/foundation_memory_guest.py --system build/final_system_extended_v3 --output build/final_foundation_memory_guest_v3
```

Actual environment: QEMU 11.1.3 TCG, one CPU and standard VGA. This gate does not
cover hardware, SMP, alternate display backends or long-term stress.

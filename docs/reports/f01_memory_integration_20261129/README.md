# F01 full-system memory integration

The rebuilt ordinary BIOS ISO passed both 1 GiB and 5 GiB guest profiles on the
same artifact. The 5 GiB guest allocated and checked a physical page at 4 GiB.
Both guests completed all 23 display checks and returned pages, processes and
objects to their original baseline after the client and display service exited.

Source commit: `a2a0609c494f4cd1faa8285c6c15d4242eac9761`. Build ID:
`8670d82667bcfbcc`. The serial transcripts, QEMU version and report are exact run outputs. The
original system manifest is identified by SHA-256 in the root external binding;
its local SDK paths are not published. Pixel dumps are losslessly gzip-compressed;
`gzip -dc 1g_framebuffer.bin.gz > 1g_framebuffer.bin` (and the corresponding 5g
command) restores the file named in the report. The root manifest records both
archive hashes and the original pixel hashes as external bindings.

Reproduce with the matching source and SDK:

```sh
python3 scripts/build.py --output-dir build/f01_final/system
XOS_QMP_TRANSPORT=pipe TMPDIR=/tmp python3 tests/foundation_memory_guest.py --system build/f01_final/system --output build/f01_final/memory_v2
```

The earlier `preflight_mount_failure.json` stopped before starting QEMU because
a linked worktree Git directory was outside the SDK mount. The successful run
mounted the common workspace parent and supplied its real Git directory; no Git
identity shim or source-binding bypass was used. Hardware, UEFI, SMP, alternate
display backends and prolonged stress are not covered by this result.

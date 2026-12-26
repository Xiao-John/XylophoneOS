# F08 explicit descriptor profile acceptance

Default 256 remains available. The explicit 512 build selects the same FD and
512-inode policy in kernel, Files, native/newlib and the separately rebuilt
static glibc SDK. The final ordinary system build is `ddafad59a7459211`.

The final real guest ran both native and glibc programs twice. Each run opened,
wrote and read 508 different files concurrently, used FD511 with CLOEXEC and
shared offset, rejected an O_TRUNC open at EMFILE without changing contents,
closed/reused descriptors and recovered the same resource counts on repeat.
The actual public queries reported 512: native/glibc sysconf(_SC_OPEN_MAX),
glibc getdtablesize and getrlimit(RLIMIT_NOFILE). The glibc build also proves
sysconf is no longer marked as an always-failing stub. Six cold offline file
samples matched expected bytes.

Host tests cover default and 512 profiles through real runtime/Files/FatFs:
24 service plus 10 native groups, 63 glibc runtime cases plus 16 real-service
groups, with ASan/UBSan on the 512 glibc path. Actual libc limits implementations
also passed ten checks in each 32/256/512 profile and seven invalid settings
were rejected. These are host tests, not guest execution.

The preliminary failures are preserved: the old FAT16 fixture root directory
filled independently of the FD quota; the corrected fixture keeps its FAT16
cluster geometry and expands only its root directory. An initial target runner
rejected the old system after a real host-tool dependency fix; a second stopped
before QEMU because the ordinary SDK does not contain a C++ libgcc bundle. The
final runner binds the compiler's actual support archive. A preliminary GNU SDK
also retained the upstream sysconf stub marker; a new complete SDK removed it
and the fixture explicitly rejects that marker. No failed report was changed
to passed, and no earlier SDK was relabeled as the final build.

Reports and logs replace local source/tool prefixes and ephemeral identity-test
temporary directories with portable labels only.
The root manifest retains their original digests and all source/artifact hashes.
Guest filenames are prefixed `guest_`; program binaries/system images are bound
by the original run file map rather than duplicated here. The production commit
and tree are recorded separately; later documentation does not change them.

```sh
python3 scripts/build.py --descriptor-capacity 512 --output-dir build/f08/system512_final
python3 scripts/build_glibc_sdk.py --descriptor-capacity 512 --archive GLIBC_ARCHIVE --output build/f08/glibc512_final --jobs 2
python3 tests/foundation_fd_capacity_guest.py --system build/f08/system512_final --glibc-sdk build/f08/glibc512_final --output build/f08/guest512_final
```

Dynamic GNU combinations, SMP, hardware and long-term stress are not qualified
by this standalone gate. Pipe/socket and other independent quotas remain.

# F03 native Files reply wait: host qualification

**All host checks in this report passed. The failed H2 guest remains failed;
fresh target builds and H3 guest qualification are separate work.** This report
binds source-only commit `72b27329eb98411c511d843544207fc7f70683f6`, tree
`3373de06bab007efb4e1228e666c5724eb678910`, on F03 documentation checkpoint
`679c0724299fb68314c46604e2d351e72531fd70`. The later documentation commit adds
these evidence copies without changing the tested source.

## Failure and scope of the correction

The second combined candidate, H2 source
`2a620d80ec5d5b8241d4a6dc87b38f76a2f34234`, used the shared 3584-byte streaming
window but still failed the unchanged modern Virtio installation gate for a
41,943,373-byte source. The runner did not observe the installation marker in
its original 900-second wait. The serial output recorded
`[files] bundle-write error=-8` and `[files] bootstrap error=-8`, then reached
the shell. That complete failed run and its independent read-only diagnostics
are retained in `docs/reports/foundation_combined_second_20261129/`.

In the Files protocol, `-8` is `status::would_block`. The native client used an
8192-iteration receive/yield limit even when its documented deadline was zero,
meaning unbounded. A scheduling count cannot determine whether a still-running
Files transaction has completed. The retained H2 disk was subsequently opened
read-only and contained a complete published dash matching the source length
and SHA-256. This supports the false client-failure diagnosis; it does not
turn the interrupted guest qualification into a pass. The cold restart,
corrupted-source and sparse-u64 stages were not reached in that run.

Only `src/user/sdk/file_client.cpp` changes production behavior in this source
commit. The other four changed paths are the native client fixture and runner,
the FB0 failure fixture, and the existing production-kernel extraction fixture.
No kernel implementation, syscall ABI, Files wire layout, F09 block driver,
installation transaction, streaming payload or guest wait budget was changed.

## Unbounded waiting and failure behavior

The client first attempts to receive the matching response. If the queue is
empty, an unbounded call now uses the existing authenticated
`ipc_wait_mode::file_reply_until` (syscall 85, mode 4) with
`thread_deadline_infinite`, the full-width `UINT64_MAX` sentinel. The kernel
checks queue readiness and registers the wait atomically. A wake resumes
receiving and validating the same request; it does not send the request again.
Mode 3 is the unrelated generic `try_send` operation and is not used here.

Only `process_error_invalid` (`-2`) enables the compatibility path for kernels
that lack mode 4. That path yields and retries receiving the same outstanding
request without imposing a polling deadline. **The old-kernel compatibility
path does not guarantee detection of Files peer death.** It can wait
indefinitely if that older kernel never delivers a reply or observable receive
error. On the current authenticated mode-4 path, an unavailable or exiting
Files service produces a broken-route result.

A malformed response, wrong request ID, nonempty receive error, or real wait
failure seals the process-local shared fallback session and returns Files I/O
error. Denied, broken, timeout, unknown and unexpected positive wait results
do not enter the compatibility path. Reinitializing a client or calling
`abort_replace()` cannot clear that failure state or send a cleanup request
over an uncertain route. A definite send rejection returns before any receive
or wait; the existing unbounded pre-publication behavior is preserved.

A valid matching Files response with service status `would_block` (`-8`) still
returns that status unchanged and leaves the session usable. Finite deadline
clock checks, deadline precedence, timeout results and compatibility sleeps
remain unchanged. GNU's existing session-owner exchange hooks retain their
existing path; this correction applies to the native fallback exchange.

## Executed checks

| Suite | Ordinary result | Sanitized result | Actual scope |
| --- | --- | --- | --- |
| Native client | 35/35 passed | 35/35 passed, UBSan | Actual `file_client.cpp`, with injected kernel traps; 13 existing finite-deadline cases plus 22 new unbounded cases |
| GNU G3 runtime | 63/63 passed | 63/63 passed, ASan + UBSan | Actual GNU FD/session logic and native exchange hooks, simulated kernel/service boundary |
| GNU Files/FatFs integration | 16/16 groups passed | 16/16 groups passed, ASan + UBSan | Actual Files service and FatFs, host image and simulated IPC/session identity |
| Kernel wait/exit extraction | 18/18 groups passed | 18/18 groups passed, ASan + UBSan | Existing production extraction runner, 13 existing groups plus 5 new infinite-reply groups |
| FB0 failure fixture | Passed | Passed, UBSan | Broken-route poison/no cleanup replay, and definite send rejection without receive/wait |

The two new delayed commit cases each observe 9000 empty receives and 9000
wait attempts before accepting the matching reply. Both assert one initial
send and request ID 1 throughout that transaction. The supported path performs
zero yields; the unsupported path yields exactly 9000 times after `-2`. A
subsequent independent ping is allowed after success, which explains
`initial_sends=1 total_sends=2` in those logs. No unbounded case consults the
clock or converts the wait to a finite sleep.

Additional native cases cover immediate and wake-ready replies, valid service
`-8`, closed/zero/unknown receives, denied/broken/timeout/unknown/positive wait
results, wrong magic/version/ID, short/oversized replies, invalid status and
data/name lengths. After uncertain failure, reinitialization, another client
and attempted abort cannot issue another send. The original 13 finite-deadline
cases remain in the same runner and passed in both configurations.

The five new kernel groups exercise mode-4 infinity, full-width time without
expiry, authenticated owner/route/direction/Files checks, unavailable peers,
service exit, client termination and late wake behavior. The fixture models
queue publication, then invokes the actual extracted production wake routine
used by `ipc_send`; it verifies that waking does not consume the queue and
completes the waiter once. It does not claim to execute an unextracted complete
`ipc_send`/`ipc_recv` path or a guest scheduler. No kernel source changed.

AddressSanitizer and UndefinedBehaviorSanitizer completed without reported
failure. LeakSanitizer was not run by the GNU and kernel runners. Native and
FB0 sanitized runs use UBSan only. The host compiler was Debian GCC/G++
14.2.0; these results are not target-toolchain or QEMU qualification.

## Commands and source binding

The executed runner commands were:

```sh
python3 -u tests/native_file_deadline_host.py --output build/f03_wait_native_ordinary
python3 -u tests/native_file_deadline_host.py --sanitize --output build/f03_wait_native_ubsan
python3 -u tests/glibc_g3_files_host.py --output build/f03_wait_g3_ordinary
python3 -u tests/glibc_g3_files_host.py --sanitize --output build/f03_wait_g3_sanitized
python3 tests/kernel_process_wait_race_test.py --output build/f03_wait_kernel_ordinary
python3 tests/kernel_process_wait_race_test.py --sanitize --output build/f03_wait_kernel_sanitized
```

[execution_commands.json](execution_commands.json) also records the two direct
FB0 compile/run sequences. Those direct compilations created no separate
compiler transcript; their success logs and executable hashes are preserved.
The six runner reports contain their original result arrays and input maps.
Each native report binds 57 source inputs, each GNU report 95, and each kernel
report 48. All recorded inputs were rechecked against frozen Git commit
`72b27329`, as recorded in [input_bindings.json](input_bindings.json). Tests ran
against the pre-commit working tree with those same bytes; no earlier commit
identity is assigned to a different source tree.

[source_review.json](source_review.json) is the verbatim source-freeze receipt,
including changed-file hashes, original report hashes and FB0 binary hashes.
[source_public_scan.json](source_public_scan.json) is the original five-file
source commit scan; it is not a scan of this subsequent documentation export.

The full repository `tests/report_manifest_check.py` was also executed. This
new report directory is compliant, but the whole-repository gate is **failed**
with 19 findings in existing report directories outside this change. All
affected directories were checked to be unchanged against the source commit;
no historical report was repaired or rewritten here. The original complete
output is retained as
[repository_manifest_check.json](repository_manifest_check.json). The new
directory's own complete index and public-path checks passed separately.

## Evidence export and remaining qualification

The directory contains 210 byte-preserved raw log files, including individual
case output, complete runner output and empty successful compile logs. It also
retains generated resource-profile headers and kernel extraction includes.
No raw log content, line endings or whitespace were rewritten.

Exactly four reports are public derivatives: the two native and two kernel
reports replace the checkout prefix in six compile-command arguments each
with `${XOS_REPO_ROOT}`. The other two runner reports and all other copied
artifacts are verbatim. [original_bindings.json](original_bindings.json)
records the original and public length/SHA-256 and every changed JSON field;
the original build reports remain unchanged. Original report hashes in the
source-freeze receipt therefore refer to those original bytes, not to their
path-parameterized public copies.

The one flat [manifest.json](manifest.json) covers every other leaf in this
directory, including the derivation ledger and explanatory files. The export
rules are stated in [export_policy.json](export_policy.json). Original binaries
are retained in the local build output and bound by hashes where recorded;
this public host report does not publish or qualify target executables.

The corrected combined candidate requires fresh ordinary systems and a fresh
GNU SDK because `file_client.cpp` is an input to both GNU SDK and terminal
adapter builds. H3 must rerun the original guest conditions into new outputs;
results belong to the separate combined report. This host report asserts no
H3 installation, cold-boot, negative-chain, GNU SDK, hardware, throughput or
complete combined-qualification pass. Earlier F03, H1 and H2 evidence retain
their original identities and outcomes.

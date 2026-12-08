# Open PR security review 20261208

## Scope and disposition

Reviewed the initially open security PRs against current main in an isolated
worktree. Merged #616, #617, #618, #619, #620, #621, #622, #623, #624, #625 and
#626, retaining their original authors and merge commits. #630 was merged by
another maintainer while this review was running. Newly opened #631 remained
an active draft with its own author and ongoing guest qualification.

Fixed #617's macOS temporary-path alias assertion, #618's valid-rename ctime
rejection, and #625's speaker-stop ordering. The latter now retires remote TSS
permissions before stopping the speaker, preventing a final remote OUT from
re-enabling sound after the stop. The production-function regression fails
against the old ordering and passes with the fix.

#614 was reconciled with the new device budget and PCI ownership tests in
`910d0c16c9d706c5108fb329f97dc43c6f3af490`. It remains open: its default image
`6e42f734c0e015c2` returns `pcm: start error=-3` for `pcm-start 57`; installed
network, sound, GPU and PCI-storage build entrypoints need profile migration
and corresponding guest coverage before merging the default change. Its reconciled
[Linux host job](https://github.com/Xiao-John/XylophoneOS/actions/runs/48032405501/job/147360493955)
passed grants, immutable PCI/default denial and DMA isolation. One earlier CI
checkout failed on an abbreviated commit; the full-SHA rerun passed.

## Verification

The persistent [qualification](../reports/open_pr_review_20261208/qualification.json)
records actual identities, tools, failures, skips and scope. The
[Linux combination CI](https://github.com/Xiao-John/XylophoneOS/actions/runs/48014078760)
passed production device grants, immutable PCI ownership, DMA quarantine,
TLB/I/O mailboxes, speaker ordering, release handoff, Files, PCM and Pumpkin.
Local ASan/UBSan checks passed 14 DHCP-policy and 21 complete DHCP/lwIP-stack
scenarios, PCM core and Pumpkin transport checks.

Commands included `python3 tests/release_version_host.py`,
`python3 tests/release_inputs_host.py`, `python3 -m unittest discover -s tests
-p 'test_xypm_ghcr*.py'`, `python3 tests/file_semantics.py`,
`python3 tests/dma_isolation_host.py --sanitize`,
`python3 tests/pcm_core_host.py`, and
`python3 tests/pumpkin_daemon_loop_host.py --sanitize`. DHCP runners used the
archive whose hash is locked in `src/ports/lwip/source_lock.json`.

The actual combined ordinary image `97773f87b33c14a1`, ISO SHA-256
`6a59c3c80c16e35462152d0e2b807987eed704717a47bda2a652c03162435705`, passed
`tests/pcm_service_guest.py` (seven checks),
`tests/package_p2_journal_recovery.py` (eleven separate recovery states), and
four-CPU hello/slow/fault execution with exact resource recovery. These runs
used local QEMU 11.1.2, separately from the pinned QEMU CI qualification.
Derived JSON summaries retain original build/ISO/runner identities; raw local
logs and commands stay in the isolated build directory.

## Failures and next work

The initial macOS release checks exposed the fixed alias/ctime issues.
Linux-specific `MAP_FIXED_NOREPLACE`, `memfd_create`, x86 assembly and
`renameat2` checks were run successfully in Linux CI. Two broader application
storage fixtures failed local linkage on an unresolved weak
`xos_file_request_id`; they are not passing evidence.

A network-enabled candidate failed to link an upstream `atoi` reference.
DHCP host results do not establish DHCP guest qualification. The existing SMP
smoke's demo exited 91 because its startup-v1 assertion is stale; a separate
hello/slow/fault four-CPU run passed. An exploratory echo run waited for input
and is not included as success. Physical hardware, arbitrary power loss and
a new release were not run.

Next steps are the explicit DMA-profile migration in #614 and completion of
the author's #631 draft. This work allocates no ABI and publishes no release.

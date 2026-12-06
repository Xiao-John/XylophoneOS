# F24/F27: retain process identity and DMA charges through quarantine

Date: 2026-12-06. Author: Codex. Branch: `codex/f24-f27-device-retirement`.
Base: `2687e25ae2f3514917b5a928a648d193647a6a70`, the published dependency
merge of F24 host adapters and the F26/F27 Files/VT-d stack.

## Concrete integration defect

A read-only `git merge-tree` check found three text conflicts: the device syscall
adapter and the two QEMU helpers. The device resolution preserved F27's boolean
CPU-unmap result and retention behavior while keeping F24's per-CPU accessors.
The QEMU helpers already contained both CPU-count and NVMe/VT-d options. The
combined build manifest keeps AP trampoline assembly and both ISA/platform
device translation sources. Initialization remains topology, exception entry,
paging, DMA deny-all, allocator, then later AP execution. LAPIC and early VT-d
windows occupy different page-table branches.

That clean text merge exposed a lifecycle gap: `revoke_process` deliberately
retains quarantined device objects, but task destruction still discarded their
owning process/root. Exec could move the old root into a staging PID while the
device mapping record remained bound to the original PID. Moreover, checking
`mapped(pid)` would miss DMA backing retained after all CPU aliases disappeared;
the existing process budget lost those page charges when CPU unmap decremented
`user_pages`.

## Completed behavior and compatibility

The production device store now reports whether it retains an owner or issuer
identity, including all live/quarantined grants and mapping records. Task
destruction attempts normal device revocation, then keeps the process, CR3,
thread metadata, reap marker and budget mask if ownership remains. Repeated
reaping cannot turn an unproved hardware stop into a completed reclamation.
Permanent quarantine intentionally retains its original process identity.
An aborted building child becomes closing/dead while retained, so its parent
cannot start it again using an already-retiring root.

Exec's existing common admission helper returns `process_error_busy` while
any device binding remains. The owner must first successfully close the grant,
or the issuer must revoke it. This tightens device-holder exec admission using
an existing error before any image, queue, handle or budget mutation. It avoids
attempting an irreversible hardware revoke halfway through exec's otherwise
atomic commit. Ordinary processes without device bindings retain their existing
replacement behavior; no ABI number, wire structure or SDK function changed.

Each device mapping also records its remaining CPU leaf count. Successful
removals transfer DMA page charges from `user_pages` to the store's unmapped
backing count; partial rollback accounts for both the still-mapped prefix and
the retained unmapped allocation. The process budget adds only the latter,
so healthy CPU mappings are not double charged. IOTLB/stop success releases the
backing and the final charge; failure retains both. Keeping the process record
also preserves all inherited budget domain bits through `budget_collect`.

Production changes are limited to `core/device_grants.hpp`, `tasks.cpp` and
`process_budget_tasks.inc`. Device authorization, exec and process-budget
contracts describe the ownership and compatibility boundary.

## Narrow verification actually run

```sh
python3 tests/dma_isolation_host.py --output "$XOS_DEVICE_RETIRE_OUTPUT/dma"
python3 tests/task_capacity_host.py --output "$XOS_DEVICE_RETIRE_OUTPUT/teardown"
```

Both existing drivers passed in ordinary host configuration. Additions to the
production store/VT-d fixture verify that complete CPU unmap followed by IOTLB
failure retains the process and two DMA page charges; repeating revoke does
not release them. Its existing partial-install and CPU-TLB failure cases now
also check one remaining CPU alias plus one retained backing charge. Normal
close clears the process binding and retained charge.

The task fixture extracts the real `destroy_task` and replacement-admission
helper unchanged. Its device-retention callback is an explicit test boundary;
the separate store fixture above covers the actual predicate. It verifies that
exec returns busy before changes, repeated reap retains CR3/TID/user pages and
budget mask, and independently completed retirement permits ordinary recovery.
Existing task capacity assertions remain in place.

`tasks.cpp` compiled with host GCC 14.2 and the repository freestanding x86-64
flags, including `-Werror`, `-Wconversion` and `-Wshadow`, with the NVMe instance
49 and required-IOMMU preprocessor profile enabled. This is an object check,
not a complete fixed-toolchain build. The final combined build/guest belongs
to the integration branch; no guest, sanitizer matrix or unrelated qualification
was added here. This module does not add automatic recovery from a permanent
DMA quarantine without an independent hardware retirement proof.

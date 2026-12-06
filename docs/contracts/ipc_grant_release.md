# Holder-local bulk grant release

`sys88` action 24, `grant_release`, releases the calling holder's reference and
all of that holder's mappings of one bulk grant. It uses the existing 40-byte
`ipc_v1_object_close` input: version 1, size 40, zero header reserved, a nonzero
owned handle and two zero reserved words. The syscall flags argument is zero.
There is no output. The SDK exposes `ipc_v1::grant_release(handle)`.

This is distinct from existing action 23, `grant_close`. Action 23 still requires
manage rights and revokes the whole object, including other holders' mappings.
Release requires only possession of the caller's handle. It never upgrades
rights or revokes another holder. A receiver with only read-mapping rights can
release its reference without obtaining authority to revoke the producer.

The feature-query extension is opt-in because older SDKs validate the known
feature mask exactly. `query_features` flags 0 and 1 retain known/supported
mask `0x1f`. New query flag `0x2` enables `grant_release` feature bit 5 (`0x20`),
returning mask `0x3f`; flag `0x3` also requests the existing direct-switch
counter. SDK callers opt in with `query_features(output, counter, true)`.
Old kernels reject the new query flag. A caller must not substitute global
manage-close when local release is unavailable.

## Atomicity and accounting

The kernel validates input shape, version and caller ownership before mutation.
It preflights every mapping belonging to that holder and grant. An active user
pin returns `busy`; insufficient reservation-table capacity for the combined
unmap returns `resources`; a VM continuation on an affected holder returns
`state`. All mappings and the handle remain intact on these failures. Foreign
holders' pins, regions and continuations do not block local release.

F07 records each grant mapping as an exact shared-owner VMA, separate from
adjacent anonymous intervals. Releasing it therefore needs no extra anonymous
fragment, even when all 256 anonymous slots are occupied. Preflight still
validates the complete holder-owned set before any page/handle change. The
baseline source mismatch and current implementation checks are recorded in
[the unified VMA contract](virtual_memory_areas.md).

After successful preflight, the kernel removes only the caller's mappings and
handle. Other references and their mappings remain usable. The final reference
reclaims the grant object and backing pages. The existing `owner_pid` and
process-tree `budget_mask` remain attached to the original grant throughout
delegation and release; releasing the original owner does not transfer or
multiply budget credits. Exit cleanup and explicit release use the same final
reference rule. A released handle cannot be reused to map, delegate or release.

Malformed input returns existing `invalid_argument`; unsupported versions
return `unsupported`; a missing, stale or foreign handle returns
`invalid_handle`. No new error numbers, handle format or wire layout are added.
The release branch runs under the existing kernel object serialization, and
cannot race another mutation between preflight and commit.

On the SMP runtime, removing a selected set of grant mappings is a two-phase
operation. The kernel first detaches and invalidates every selected leaf while
retaining all data references, empty page tables, VMAs, handles and charges.
If any CPU acknowledgement fails, it restores the detached leaves in those
retained tables and returns `resources`; the holder's original mapping set and
handle remain intact. Only after every leaf is acknowledged does it release
the mapping references and handle. Global manage-close applies the same rule
across all holders, and exec preflight applies it across the caller's grants.
The user-fault path rechecks a restored PTE after acquiring kernel ownership,
so a fault captured during a rolled-back detach is retried with current access
rights rather than incorrectly terminating the holder.

A failed `grant_map` construction is different: it has no published map ID.
If its rollback cannot obtain an invalidation acknowledgement, the kernel keeps
an internal pending-cleanup record for the installed prefix and the complete
reserved VMA. Its mapping references and actual installed-page charges remain
owned. A bounded scheduler retry, holder release or process teardown can finish
cleanup; a failed rollback never makes the record available for reuse. Process
reaping retains the process/root until its grant cleanup succeeds. This adds
no public handle format or error number and does not authorize another holder
to revoke the grant. See the
[SMP grant reclamation receipt](../work_log/913cad38_f24_grant_reclamation_failure.md).

Readiness pages require both bulk grant and local release features before the
service advertises page support. Their writer has read, write and delegate
rights, with no manage right. Either process can retire its own mapping while
the other retains a safe reference. Explicit service stop, client detach,
owner exit and client exit do not asynchronously remove the other reader's
mapping.

Rollback retains the prior kernel and matching SDK. A new service fails closed
for readiness-page capability on a kernel without local release; legacy finite
socket readiness remains available. Qualification reports separately identify
the host preflight checks and actual guest lifetime, quota and ownership cases.

## Holder-authenticated reference snapshot (F28)

`sys88` action 31, `grant_reference_snapshot`, observes one grant through an
existing handle belonging to the caller. Its purpose is to let a producer keep
its original resource charge until disconnected consumers have actually retired
their references. Local release alone cannot report that condition. The existing
action 27 resource snapshot reports system-wide pools to the bootstrap supervisor;
it cannot identify the lifetime of a particular grant and is not authority for
an ordinary holder. Global close would remove live readers' mappings, so it is
not a substitute for observing their retirement.

The independent version-1 request and response is 40 bytes, aligned to 8 bytes:

| Offset | Field | Input and successful output |
| --- | --- | --- |
| 0 | `ipc_v1_header` (16 bytes) | Version 1, size 40, reserved zero; preserved on success. |
| 16 | `u64 handle` | Existing caller-owned grant handle; preserved on success. |
| 24 | `u32 holders` | Zero on input; all live handle references to this grant on output. |
| 28 | `u32 mappings` | Zero on input; all live mapping records of this grant on output. |
| 32 | `u64 reserved` | Zero on input and output. |

Arg3 must be zero. Any live holder, including a holder with only read-mapping
rights, may query. There is no new permission, manage requirement, identity
disclosure, mapping address or page content. Counts include the caller; multiple
handles in one process count separately, and mappings count records, not pages.
Unrelated objects do not contribute. A foreign, stale or released handle returns
`invalid_handle`; malformed fields or flags return `invalid_argument`; unsupported
versions return `unsupported`; an invalid buffer returns `address`; a closing
caller returns `state`. Every failure leaves the request/output bytes unchanged.

The complete count runs under existing kernel object serialization with
delegation, mapping, release, close and process cleanup. Observation creates no
grant objects or references and changes no mapping, grant owner or tree budget.
It is a snapshot, not a reservation against subsequent delegation. A
producer must stop its own new delegations before using the count for retirement.
For a producer retaining exactly one handle and one private mapping, `holders=1`
and `mappings=1` mean that no consumer reference or mapping remains. An unmapped
producer instead expects zero mappings. It may then attempt local release and
return its service-level charge only after release succeeds. Any unexpected
count, query failure or release failure retains the original charge for retry.

The SDK exposes `ipc_v1::query_grant_references(handle, output)` and preserves
`output` on every failure, including an invalid response shape. No feature mask,
query flag, error number or existing action changes. An older kernel returns
`unsupported`; a service depending on this retirement observation must fail
closed for that capability rather than infer per-object lifetime from global
counts. Existing callers and readers need no change.

The focused host fixture executes the production snapshot, syscall validation,
mapping removal, preflight, local release and global destruction functions with
page-table/refcount boundaries supplied by the fixture. It covers retained and
pinned read-only holders, both release orders, duplicate references, unrelated
objects, stale handle reuse, global close and failure output preservation.
Its ASan/UBSan result is host evidence; combined service/guest qualification is
recorded separately.

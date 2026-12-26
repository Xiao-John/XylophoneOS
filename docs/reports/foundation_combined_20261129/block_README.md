# H3 combined block-backend regression

**Passed: 13 checks across eight independent QEMU boots.** All runs use
production source `49ba054a014c30dd3ad7bb54613c1275c5e83125`, tree `dca63bace8adacda422d48ff2c96f5724c950941`, and fresh `_v3` outputs. Both
ordinary systems use FD 512, anonymous VMA 512, other VMA 1024 and
`vm1_probe=false`; each fixture uses its own system's matching native SDK.

| Backend | System build | Boots | Checks |
| --- | --- | ---: | ---: |
| ATA primary master | `8619656f7f2d1091` | 2 | 3 |
| Modern Virtio | `49749d3cc927b568` | 3 | 5 |
| Transitional device using modern capabilities | `49749d3cc927b568` | 3 | 5 |

Each disk has a 16 MiB FAT16 volume in the first MBR partition at LBA 2048.
FatFs discovers the partition while the backend addresses the raw whole device.
Real Files writes and syncs 8193 deterministic bytes. QEMU exits and a fresh
QEMU process boots the same disk and checks every byte; offline host export
then checks every byte again. All three actual exported payloads are retained.

Both Virtio profiles add a fresh read-only boot. Replacement returns
`read_only_volume`, existing bytes remain readable, actual FLUSH succeeds and
the complete before/after disk digest is unchanged. Every guest phase also
checks denial of sealed Files bootstrap authority to an ordinary process and
malformed-request errors. `block_bench` uses the selected backend. Unexpected
faults are rejected; only the existing exact startup isolation probe is allowed.

The systems each matched all 2524 source entries and 328 system/SDK artifacts
before and after the three suites. The original run inventories matched all
9 + 12 + 12 indexed files. QEMU 11.1.3 used TCG, `pc-i440fx-10.0`, one CPU,
512 MiB RAM, disabled networking and QMP FIFO transport. Virtio cases attach
no ATA work disk; the native driver uses sealed PCI instance 49.

## Reproduction

```sh
python3 scripts/build.py --output-dir build/final_system_extended_v3 --descriptor-capacity 512 --vma-anonymous-capacity 512 --vma-other-capacity 1024
python3 scripts/build.py --output-dir build/final_system_virtio49_v3 --descriptor-capacity 512 --vma-anonymous-capacity 512 --vma-other-capacity 1024 --virtio-block-instance 49
export XOS_QMP_TRANSPORT=pipe
export TMPDIR=/tmp
python3 -u tests/virtio_block_guest.py --partitioned --backend ata --system build/final_system_extended_v3 --output build/final_block_ata_guest_v3
python3 -u tests/virtio_block_guest.py --partitioned --backend virtio --system build/final_system_virtio49_v3 --output build/final_block_virtio_guest_v3
python3 -u tests/virtio_block_guest.py --partitioned --backend virtio-transitional --system build/final_system_virtio49_v3 --output build/final_block_transitional_guest_v3
```

The runner files and expected assertions were unchanged. Use fresh outputs.
Actual arguments, times, exit codes, source identity and before/after bindings
are in [block_execution.json](block_execution.json). Original build-time
qualification fields remain intact; the suite reports describe later tests.

## Evidence and limits

All three reports, 24 serial/QEMU logs, three payloads, three runner logs and
the execution receipt retain their original bytes. Both emitted serial naming
forms are preserved and do not count as extra checks. Portable QEMU recipes
were emitted by the original runner, so no report-content substitution was
needed. [block_original_bindings.json](block_original_bindings.json) binds
original outputs, the three original inventories and build manifests; the
single combined root manifest covers the public files. No older report was
edited or rebound.

This is normal sync and independent cold-restart evidence on disposable QEMU
disks. It does not qualify arbitrary power loss, physical hardware or cloud
instances, NVMe, legacy Virtio I/O-port transport, IOMMU/untrusted DMA isolation,
hotplug, online resize, SMP or long-term stress. It adds no new host-driver or
GNU libc compatibility claim. The separate large F03 streamed-install suite
has its own outcome and is not inferred from these 8193-byte tests.

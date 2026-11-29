# Combined foundation block-backend regression

**Passed: ATA, modern Virtio and transitional-modern Virtio, with 13 recorded
checks across eight independent QEMU boots.** Production source is frozen at
`259b4b962ba48e509e72332fe1e74bb4520ec1c8`, tree
`7aeac27eea1f14ec0282ab287db79fcc2d4910b5`.

Both selected systems use FD 512, anonymous VMA 512 and other VMA 1024, with the
ordinary kernel profile (`vm1_probe=false`). The ATA system build is
`946b7bec8a279878`; the Virtio system build is `755696607e880f6b`, sealing PCI
instance 49 to the initial Files service. All fixtures use their own matching
system's native SDK.

## Actual guest results

| Backend | System build | Boots | Checks | Result |
|---|---|---:|---:|---|
| ATA primary master | `946b7bec8a279878` | 2 | 3 | Write/sync, fresh-process cold read, offline exact readback and ordinary-process authority denial passed. |
| Modern Virtio | `755696607e880f6b` | 3 | 5 | The same persistence checks plus a fresh read-only boot, real FLUSH and unchanged whole-disk digest passed. |
| Transitional device using modern capabilities | `755696607e880f6b` | 3 | 5 | The same persistence and read-only checks passed through the modern capability interface. |

Each disposable disk contains a 16 MiB FAT16 volume in the first MBR partition,
starting at LBA 2048. FatFs discovers that partition while the selected backend
continues to address the raw whole device. The real Files service writes and
syncs a deterministic 8,193-byte payload, then every byte is checked after QEMU
has exited and a new QEMU process has booted the same disk. A final offline host
export independently checks every byte. All three raw readback files are in
this package.

Each Virtio profile adds a third boot with the device read-only. Files returns
`read_only_volume` for the attempted replacement, existing bytes remain readable,
and an actual FLUSH succeeds. The runner compares the complete disk digest
before and after that boot and requires equality. The ATA case does not claim
Virtio's read-only feature qualification.

Every guest phase also verifies that an ordinary process is denied the sealed
Files bootstrap device authority and that malformed bootstrap requests return
the documented errors. The fixture exercises `block_bench` through the selected
backend. The runner rejects unexpected guest faults; only the exact existing
startup isolation probe is allowed.

The two systems each passed complete source-set and artifact verification before
and after acceptance: 2,524 source entries and 328 system/SDK artifact entries.
The three original run inventories were also verified, matching all 9 + 12 + 12
indexed files. QEMU 11.1.3 used `pc-i440fx-10.0`, TCG, one CPU, 512 MiB RAM and no
network. Virtio cases attach no ATA work disk. The command recipes in the raw
reports distinguish modern and transitional PCI options and each read-only boot.

## Reproduction

With the pinned XOS toolchain, these commands reproduce the selected builds and
the three unmodified acceptance entry points:

```sh
python3 scripts/build.py --output-dir build/final_system_extended --descriptor-capacity 512 --vma-anonymous-capacity 512 --vma-other-capacity 1024
python3 scripts/build.py --output-dir build/final_system_virtio49 --descriptor-capacity 512 --vma-anonymous-capacity 512 --vma-other-capacity 1024 --virtio-block-instance 49
export XOS_QMP_TRANSPORT=pipe
python3 -u tests/virtio_block_guest.py --partitioned --backend ata --system build/final_system_extended --output build/final_block_ata_guest
python3 -u tests/virtio_block_guest.py --partitioned --backend virtio --system build/final_system_virtio49 --output build/final_block_virtio_guest
python3 -u tests/virtio_block_guest.py --partitioned --backend virtio-transitional --system build/final_system_virtio49 --output build/final_block_transitional_guest
```

Acceptance output directories must be fresh. The actual run arguments, times,
exit codes, source identities and selected policies are in `execution.json`.
Original build-time qualification fields are retained in `system_binding.json`;
they are not rewritten to describe subsequent guest runs.

## Evidence integrity

All three reports, all original serial/QEMU logs, the three payload files,
runner logs and the execution receipt retain their original bytes. Only
filenames gain a backend prefix when copied into this flat directory. The
runner itself already emits portable QEMU recipes, so report contents require
no path transformation. Both original serial naming forms are preserved where
the runner emits identical copies; they do not count as separate checks.

The root manifest covers every published file and retains each original run
manifest's digest, input bindings and full original file inventory. System ISO
images and probe ELF binaries are identified external, rebuildable artifacts;
this package does not claim to publish those binaries. No historical frozen
report was edited or rebound.

## Limits

These are normal sync-and-cold-restart tests on disposable QEMU disks. They do
not establish power-loss atomicity, physical hardware or cloud-instance
qualification, NVMe, legacy Virtio I/O-port transport, IOMMU/untrusted DMA
isolation, hotplug, online resize, SMP or long-term stress. No new host-driver
qualification or GNU libc compatibility result is claimed by these guest runs.

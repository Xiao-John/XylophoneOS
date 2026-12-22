# F09 block geometry and lifecycle acceptance

Production source is recorded in the root manifest. A newly built ATA system
`827547fce0414c4f` and Virtio system `9a7b604fc4f033f5` passed the partitioned
work-disk acceptance. All backends wrote/synced 8193 bytes through real Files,
booted a new QEMU process and read every byte, then passed offline host export.
Modern and transitional-modern Virtio also booted a third time with the device
read-only: the Files write returned read-only-volume, reads and actual FLUSH
worked, and the entire disk hash remained unchanged. Ordinary processes were
denied the sealed Files device authority in every phase.

The raw guest reports, serial output, QEMU logs and readback bytes are preserved.
Reports use the runner's portable command recipes. Their original basenames
are prefixed with ata/modern/transitional here. Program binaries and system
images are bound by the original run manifests in the root external bindings;
they are reproduced from source rather than duplicated in this report.
The two host JSON exports replace local source/compiler paths with portable
labels only; original report digests and all source hashes are retained.

Host coverage: 29 diskio lifecycle/arithmetic checks; production Virtio model
with ASan/UBSan, 65536 queue wraps, 14 profiles, nine completion faults, two
timeout/reset variants and eight geometry variants. The 3,159,511 assertions
include repeated model bounds checks and are not that many independent cases.
LeakSanitizer is not included in the driver runner.

```sh
python3 tests/fatfs_diskio_cases.py
python3 tests/virtio_block_host.py --sanitize --output build/f09_virtio_host
python3 scripts/build.py --output-dir build/f09_ata
python3 tests/virtio_block_guest.py --system build/f09_ata --backend ata --partitioned --output build/f09_ata_guest
python3 scripts/build.py --output-dir build/f09_virtio --virtio-block-instance 49
python3 tests/virtio_block_guest.py --system build/f09_virtio --backend virtio --partitioned --output build/f09_modern_guest
python3 tests/virtio_block_guest.py --system build/f09_virtio --backend virtio-transitional --partitioned --output build/f09_transitional_guest
```

Actual cloud/physical hardware, NVMe, legacy Virtio I/O, power-loss atomicity,
untrusted DMA isolation, hotplug, online resize and SMP are not qualified.

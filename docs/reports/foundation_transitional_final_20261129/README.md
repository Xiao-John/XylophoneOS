# Transitional PCI with modern Virtio transport acceptance

**Recorded status:** `passed`.

Write/sync, readback after an independent emulator cold boot and exact offline readback passed; ordinary-process bootstrap claims were denied in both phases.

This package is a minimal semantic summary. Complete run records and the prior full candidate are retained privately; they are not included here or offered as a public download. The private-candidate digest in the root manifest is an integrity reference, not a retrieval link.

## Identity and scope

- Profile: `virtio_block_modern`.
- System build: `a665f1b41b6697b2`.
- Source reference: `86537d8c9555dd1901fe2ca9056b9a2d1106696a`.

Result counts, failure causes and limits are in `report.json`. The manifest covers exactly this README and that summary. No new execution was performed while producing these files. The summary cannot replace review of the privately retained original run details.

## Limits

- physical_cloud_host
- nvme
- legacy_virtio_io_port_transport
- power_loss_atomicity
- untrusted_dma_isolation
- hotplug
- smp

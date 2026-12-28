# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Available device mechanisms; hardware qualification is recorded separately."""


def device_manifest_entry():
    return {
        "abi_version": 1,
        "syscall": 112,
        "status": "implemented_unverified",
        "operations": ["grant", "query", "map", "unmap", "dma_alloc", "dma_release",
                       "irq_bind", "irq_wait", "irq_ack", "revoke", "close", "bootstrap_claim",
                       "memory_claim", "lend_extent", "return_extent", "pci_boot_entry"],
        "profile": "exclusive_unused_pci_network_or_modern_virtio_block_or_sound_function",
        "authority": "bootstrap_supervisor_owned_building_child",
        "bootstrap_claim": {"operation": 12, "authority": "kernel_initial_files_identity",
                            "configuration": "build_sealed_storage_instance", "rights": ["query", "mmio", "dma"],
                            "caller_selected_fields": []},
        "pci_boot_entry": {"operation": 16, "platform": "pc", "authority": "initial_supervisor_image",
                           "input_bytes": 16, "output_bytes": 32, "max_entries": 1024,
                           "lifetime": "immutable_until_reboot", "grants_rights": False},
        "dma_isolation": "default_deny_without_iommu",
        "trusted_dma_compatibility": "explicit_build_profile_outside_malicious_device_boundary",
        "dma_devices": ["virtio_net_pci_1af4_1041", "virtio_net_modern_capabilities_1af4_1000",
                        "virtio_block_pci_1af4_1042", "virtio_block_modern_capabilities_1af4_1001",
                        "virtio_sound_pci_1af4_1059_class_0401"],
        "dma_release": "kernel_observed_virtio_reset_or_quarantine",
        "guest_qualification": "not_run",
    }

# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Callable IPC v1 features and their separate guest qualification."""


def ipc_v1_manifest_entry():
    return {
        "abi_version": 1,
        "syscall": 88,
        "status": "supported",
        "features": [
            "endpoint_call_v1",
            "deadline_v1",
            "notification_v1",
            "wait_set_v1",
            "bulk_grant_v1",
            "grant_release_v1",
            "delegation_consent_v1",
        ],
        "guest_qualification": {
            "endpoint_call_v1": "previously_qualified",
            "deadline_v1": "previously_qualified",
            "notification_v1": "previously_qualified",
            "wait_set_v1": "previously_qualified",
            "bulk_grant_v1": "not_run",
            "grant_release_v1": "not_run",
            "delegation_consent_v1": "not_run",
        },
        "delegation_policy": "receiver_one_shot_consent",
        "resource_snapshot": {
            "action": 27, "version": 1, "bytes": 96,
            "authority": "bootstrap_supervisor", "guest_qualification": "not_run",
        },
        "handle_profile": {
            "action": 30, "version": 1, "bytes": 32,
            "default": 8, "extended": 16, "guest_qualification": "not_run",
        },
        "grant_reference_snapshot": {
            "action": 31, "version": 1, "bytes": 40,
            "authority": "existing_grant_holder", "mutation": False,
            "counts": ["all_live_handle_references", "all_live_mapping_records"],
            "guest_qualification": "not_run",
        },
        "qualification_scope": "previously_qualified records predate the receiver-consent policy; current guest qualification is separate",
    }

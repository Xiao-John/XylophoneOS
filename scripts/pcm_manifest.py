# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Frozen PCM service metadata shared by native SDK variants."""


def pcm_manifest_entry():
    return {
        'service': 'xos-pcm', 'wire_version': 1, 'header_bytes': 64,
        'maximum_payload_bytes': 3840, 'snapshot_bytes': 72,
        'rate': 48000, 'channels': 2, 'format': 's16le',
        'application_sessions': 4, 'reserved_controller_sessions': 1,
        'queue_frames_per_session': 2048, 'hardware_period_frames': 480,
        'hardware_periods': 2, 'driver_dma_bytes': 32768,
        'server_selection': 'verified_service_pid',
        'operations': {'information': 1, 'write': 2, 'status': 3,
                       'drain': 4, 'cancel': 5, 'close': 6, 'stop': 7},
        'automatic_replay': False, 'guest_qualification': 'not_run_by_sdk_build',
    }

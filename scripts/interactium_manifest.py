# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Describe the ordinary copied multiwindow protocol independently of libc."""


def interactium_manifest_entry():
    return {'wire_version': 1, 'header_bytes': 48, 'message_bytes_max': 4096,
            'service_name': 'interactium', 'transport_syscalls': [84, 85, 86],
            'client_header': 'xos/interactium_client.hpp',
            'authority': 'private_controller_admission_pid_image_generation_and_endpoint_session',
            'control': {'wire_version': 1, 'request_bytes': 56, 'response_bytes': 32,
                        'transport_syscall': 81, 'identity_syscall': 90,
                        'header': 'xos/interactium_control_abi.hpp',
                        'controller_header': 'xos/interactium_control.hpp',
                        'deadline_ns': 5000000000, 'delegate_launchers_max': 1,
                        'gui_clients_may_delegate': False},
            'admission': {'desktop_reserved': 1, 'applications_max': 3, 'per_pid_connections_max': 1,
                          'hello_deadline_ns': 2000000000, 'activation': 'once_per_explicit_launch',
                          'ordinary_exec': 'no_implicit_gui_authority'},
            'sessions_max': 4, 'windows_per_session_max': 8, 'drawable_surfaces_global_max': 8,
            'drawable_reservation_per_session': 1, 'drawable_single_session_max': 5,
            'drawable_borrowing': 'unreserved_slots_only_no_eviction',
            'surface_width_max': 800, 'surface_height_max': 600,
            'pixel_format': 'ARGB8888_premultiplied', 'transport': 'bounded_copied_tiles',
            'shared_upload': {'capability': 1, 'operations': [15, 16, 17],
                              'bytes_per_session': 65536, 'grants_per_session': 1,
                              'transport_syscall': 88, 'client_mapping_rights': 3,
                              'snapshot': 'private_copy_before_pixel_validation',
                              'lifetime': 'connection_scoped_revocable_grant',
                              'release': 'client_local_release_then_service_revoke'},
            'deadline': 'caller_absolute_monotonic_ns', 'automatic_replay': False,
            'frame_commit': 'private_staging_to_front', 'damage': 'derived_from_accepted_tiles',
            'display_backend': 'exclusive_display_v1', 'guest_qualification': 'separate_matching_run'}

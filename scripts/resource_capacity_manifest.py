# SPDX-License-Identifier: Apache-2.0
"""Publish the same default resource policy exported in the SDK C header."""
from pathlib import Path
import re
ROOT = Path(__file__).resolve().parents[1]

def resource_capacity_manifest_entry():
    source = (ROOT / 'src/shared/include/xos/resource_capacity.h').read_text()
    values = {name: int(value) for name, value in re.findall(r'^#\s*define\s+(XOS_\w+)\s+(\d+)\s*$', source, re.M)}
    fd = values['XOS_DESCRIPTOR_CAPACITY']
    return {'version': 1, 'processes': values['XOS_PROCESS_CAPACITY'],
            'kernel_limits_query': {'syscall': 21, 'mode': 1, 'version': 1, 'bytes': 64,
                                    'scope': 'system_ceilings_and_caller_owned_usage',
                                    'authority_or_reservation': False},
            'system_threads': values['XOS_SYSTEM_THREAD_CAPACITY'],
            'thread_profile': {'syscall': 52, 'configure_mode': 1, 'request_bytes': 24,
                              'legacy_limit': 4, 'maximum': values['XOS_CONFIGURABLE_THREAD_CAPACITY'],
                              'fixed_after': 'first_successful_reservation'},
            'extended_thread_profile': {'syscall': 52, 'configure_mode': 2, 'request_bytes': 24,
                                        'maximum': values['XOS_EXTENDED_THREAD_CAPACITY'],
                                        'arena_begin': '0x220000000000', 'slot_bytes': 4194304,
                                        'fixed_after': 'first_successful_reservation'},
            'descriptors': fd, 'open_descriptions_per_process': fd,
            'file_handles_per_session': fd, 'file_sessions': values['XOS_PROCESS_CAPACITY'],
            'file_descriptions_system': fd * 4, 'file_objects_system': values['XOS_FILE_OBJECT_CAPACITY'],
            'storage': 'owned_kernel_pages_and_stable_process_heap_chunks', 'guest_qualification': 'not_run'}

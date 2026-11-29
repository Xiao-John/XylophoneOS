# SPDX-License-Identifier: Apache-2.0
"""Bind the selected resource policy to matching system and SDK headers."""
from pathlib import Path
import re
ROOT = Path(__file__).resolve().parents[1]

def capacity_values(vma_anonymous_capacity=None, vma_other_capacity=None):
    source = (ROOT / 'src/shared/include/xos/resource_capacity.h').read_text()
    values = {name: int(value) for name, value in re.findall(r'^#\s*define\s+(XOS_\w+)\s+(\d+)\s*$', source, re.M)}
    for name, value in (('XOS_VMA_ANONYMOUS_CAPACITY', vma_anonymous_capacity),
                        ('XOS_VMA_OTHER_CAPACITY', vma_other_capacity)):
        if value is not None:
            if type(value) is not int or not 32 <= value <= 4096:
                raise ValueError(name + ' must be in 32..4096')
            values[name] = value
    return values


def write_resource_profile(include_root, vma_anonymous_capacity=None, vma_other_capacity=None):
    values = capacity_values(vma_anonymous_capacity=vma_anonymous_capacity, vma_other_capacity=vma_other_capacity)
    lines = ['/* SPDX-License-Identifier: Apache-2.0 */',
             '#ifndef XOS_RESOURCE_PROFILE_H', '#define XOS_RESOURCE_PROFILE_H 1']
    for name in ('XOS_VMA_ANONYMOUS_CAPACITY', 'XOS_VMA_OTHER_CAPACITY'):
        value = values[name]
        lines += [f'#if defined({name}) && {name} != {value}',
                  '#error "conflicting XOS resource profile"', '#endif',
                  f'#ifndef {name}', f'#define {name} {value}', '#endif']
    lines += ['#endif', '']
    path = Path(include_root) / 'xos/resource_profile.h'
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.is_symlink():
        raise ValueError('resource profile must not be a symlink')
    path.write_text('\n'.join(lines))
    return path


def resource_capacity_manifest_entry(vma_anonymous_capacity=None, vma_other_capacity=None):
    values = capacity_values(vma_anonymous_capacity=vma_anonymous_capacity, vma_other_capacity=vma_other_capacity)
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
            'virtual_memory': {'syscall': 67, 'capacity_operation': 6, 'query_bytes': 128,
                               'anonymous_fragments': values['XOS_VMA_ANONYMOUS_CAPACITY'],
                               'other_fragments': values['XOS_VMA_OTHER_CAPACITY'],
                               'anonymous_reserved_bytes': 8 << 40, 'reservation_bytes': 4 << 40,
                               'page_batch': 4096, 'guest_qualification': 'not_run'},
            'storage': 'owned_kernel_pages_and_stable_process_heap_chunks', 'guest_qualification': 'not_run'}

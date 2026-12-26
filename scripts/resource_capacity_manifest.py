# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Bind the selected resource policy to matching system and SDK headers."""
from pathlib import Path
import re
ROOT = Path(__file__).resolve().parents[1]

def capacity_values(descriptor_capacity=None, vma_anonymous_capacity=None, vma_other_capacity=None,
                    *, files_handle_capacity=None, files_object_capacity=None, files_description_capacity=None):
    headers = ROOT / 'src/shared/include/xos'
    source = '\n'.join((headers / name).read_text() for name in ('resource_capacity.h', 'pipe_capacity.h'))
    values = {name: int(value) for name, value in re.findall(r'^#\s*define\s+(XOS_\w+)\s+(\d+)\s*$', source, re.M)}
    if descriptor_capacity is not None:
        if type(descriptor_capacity) is not int or not 32 <= descriptor_capacity <= 512 or descriptor_capacity % 32:
            raise ValueError('descriptor capacity must be a multiple of 32 in 32..512')
        values['XOS_DESCRIPTOR_CAPACITY'] = descriptor_capacity
        # A selected larger FD profile also has enough inode/FatFs lock slots
        # for distinct files. Socket and pipe quotas remain separately stated.
        values['XOS_FILE_OBJECT_CAPACITY'] = max(values['XOS_FILE_OBJECT_CAPACITY'], descriptor_capacity)
    if files_object_capacity is not None:
        if type(files_object_capacity) is not int or not 32 <= files_object_capacity <= 512:
            raise ValueError('Files object capacity must be in 32..512')
        values['XOS_FILE_OBJECT_CAPACITY'] = files_object_capacity
    if files_handle_capacity is None:
        files_handle_capacity = values['XOS_DESCRIPTOR_CAPACITY']
    if type(files_handle_capacity) is not int or not 32 <= files_handle_capacity <= 512:
        raise ValueError('Files handle capacity must be in 32..512')
    values['XOS_FILE_HANDLE_CAPACITY'] = files_handle_capacity
    if files_description_capacity is None:
        files_description_capacity = values['XOS_DESCRIPTOR_CAPACITY'] * 4
    if type(files_description_capacity) is not int or not 32 <= files_description_capacity <= 2048:
        raise ValueError('Files description capacity must be in 32..2048')
    values['XOS_FILE_DESCRIPTION_CAPACITY'] = files_description_capacity
    for name, value in (('XOS_VMA_ANONYMOUS_CAPACITY', vma_anonymous_capacity),
                        ('XOS_VMA_OTHER_CAPACITY', vma_other_capacity)):
        if value is not None:
            if type(value) is not int or not 32 <= value <= 4096:
                raise ValueError(name + ' must be in 32..4096')
            values[name] = value
    return values


def resource_profile_bytes(descriptor_capacity=None, vma_anonymous_capacity=None, vma_other_capacity=None,
                           *, files_handle_capacity=None, files_object_capacity=None,
                           files_description_capacity=None, legacy=False, legacy_descriptions=False):
    values = capacity_values(descriptor_capacity, vma_anonymous_capacity=vma_anonymous_capacity,
                             vma_other_capacity=vma_other_capacity, files_handle_capacity=files_handle_capacity,
                             files_object_capacity=files_object_capacity,
                             files_description_capacity=files_description_capacity)
    names = ('XOS_DESCRIPTOR_CAPACITY', 'XOS_FILE_OBJECT_CAPACITY',
             'XOS_VMA_ANONYMOUS_CAPACITY', 'XOS_VMA_OTHER_CAPACITY')
    if not legacy:
        names += ('XOS_FILE_HANDLE_CAPACITY',)
    elif values['XOS_FILE_HANDLE_CAPACITY'] != values['XOS_DESCRIPTOR_CAPACITY']:
        raise ValueError('legacy resource profile requires matching FD and Files handle capacity')
    if not legacy and not legacy_descriptions:
        names += ('XOS_FILE_DESCRIPTION_CAPACITY',)
    elif values['XOS_FILE_DESCRIPTION_CAPACITY'] != values['XOS_DESCRIPTOR_CAPACITY'] * 4:
        raise ValueError('legacy resource profile requires FD-derived Files description capacity')
    lines = ['/* SPDX-License-Identifier: Apache-2.0 */',
             '#ifndef XOS_RESOURCE_PROFILE_H', '#define XOS_RESOURCE_PROFILE_H 1']
    for name in names:
        value = values[name]
        lines += [f'#if defined({name}) && {name} != {value}',
                  '#error "conflicting XOS resource profile"', '#endif',
                  f'#ifndef {name}', f'#define {name} {value}', '#endif']
    lines += ['#endif', '']
    return '\n'.join(lines).encode('ascii')


def write_resource_profile(include_root, descriptor_capacity=None, vma_anonymous_capacity=None,
                           vma_other_capacity=None, *, files_handle_capacity=None, files_object_capacity=None,
                           files_description_capacity=None):
    data = resource_profile_bytes(descriptor_capacity, vma_anonymous_capacity, vma_other_capacity,
                                  files_handle_capacity=files_handle_capacity, files_object_capacity=files_object_capacity,
                                  files_description_capacity=files_description_capacity)
    path = Path(include_root) / 'xos/resource_profile.h'
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.is_symlink():
        raise ValueError('resource profile must not be a symlink')
    path.write_bytes(data)
    return path


def copy_resource_profile(source_include, target_include):
    """Preserve the installed SDK policy when staging private native headers."""
    source = Path(source_include) / 'xos/resource_profile.h'
    if source.is_symlink() or not source.is_file():
        raise ValueError('selected SDK must provide a regular resource profile')
    target = Path(target_include) / 'xos/resource_profile.h'
    if target.is_symlink():
        raise ValueError('resource profile must not be a symlink')
    data = source.read_bytes()
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(data)
    return target


def resource_options_from_manifest(policy):
    """Restore all selectable budgets; incomplete SDK policies need rebuilding."""
    try:
        vm = policy['virtual_memory']
        options = {'descriptor_capacity': policy['descriptors'],
                   'files_handle_capacity': policy['file_handles_per_session'],
                   'files_object_capacity': policy['file_objects_system'],
                   'files_description_capacity': policy['file_descriptions_system'],
                   'vma_anonymous_capacity': vm['anonymous_fragments'],
                   'vma_other_capacity': vm['other_fragments']}
    except (KeyError, TypeError) as error:
        raise ValueError('selected SDK lacks the complete FD/Files/VMA resource policy') from error
    expected = resource_capacity_manifest_entry(**options)
    for key in ('descriptors', 'open_descriptions_per_process', 'file_handles_per_session',
                'file_descriptions_system', 'file_objects_system'):
        if policy.get(key) != expected[key]:
            raise ValueError('C SDK resource policy differs: ' + key)
    for key in ('anonymous_fragments', 'other_fragments'):
        if vm.get(key) != expected['virtual_memory'][key]:
            raise ValueError('C SDK resource policy differs: virtual_memory.' + key)
    return options


def match_dynamic_files_policy(c_policy, native_policy):
    """Validate each SDK's policy and agree on the shared Files service quota."""
    c_options = resource_options_from_manifest(c_policy)
    native_options = resource_options_from_manifest(native_policy)
    if c_options['files_handle_capacity'] != native_options['files_handle_capacity']:
        raise ValueError('C and native SDK Files handle capacities differ')
    if c_options['files_object_capacity'] != native_options['files_object_capacity']:
        raise ValueError('C and native SDK Files object capacities differ')
    if c_options['files_description_capacity'] != native_options['files_description_capacity']:
        raise ValueError('C and native SDK Files description capacities differ')
    return native_options


def resource_capacity_manifest_entry(descriptor_capacity=None, vma_anonymous_capacity=None,
                                     vma_other_capacity=None, *, files_handle_capacity=None, files_object_capacity=None,
                                     files_description_capacity=None):
    values = capacity_values(descriptor_capacity, vma_anonymous_capacity=vma_anonymous_capacity,
                             vma_other_capacity=vma_other_capacity, files_handle_capacity=files_handle_capacity,
                             files_object_capacity=files_object_capacity,
                             files_description_capacity=files_description_capacity)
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
            'file_handles_per_session': values['XOS_FILE_HANDLE_CAPACITY'],
            'file_sessions': values['XOS_PROCESS_CAPACITY'],
            'file_descriptions_system': values['XOS_FILE_DESCRIPTION_CAPACITY'],
            'file_objects_system': values['XOS_FILE_OBJECT_CAPACITY'],
            'pipes': {'native_references_max': values['XOS_NATIVE_PIPE_REFERENCE_CAPACITY'],
                      'global_pipe_objects_max': values['XOS_SYSTEM_PIPE_CAPACITY']},
            'virtual_memory': {'syscall': 67, 'capacity_operation': 6, 'query_bytes': 128,
                               'anonymous_fragments': values['XOS_VMA_ANONYMOUS_CAPACITY'],
                               'other_fragments': values['XOS_VMA_OTHER_CAPACITY'],
                               'anonymous_reserved_bytes': 8 << 40, 'reservation_bytes': 4 << 40,
                               'page_batch': 4096, 'guest_qualification': 'not_run'},
            'storage': 'owned_kernel_pages_and_stable_process_heap_chunks', 'guest_qualification': 'not_run'}

#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Read the available Linux host budget before a bounded foundation run."""

import argparse
import json
import os
from pathlib import Path
import shutil
import sys


MIB = 1024 * 1024


def read_memory(proc_root):
    fields = {}
    for line in (proc_root / 'meminfo').read_text().splitlines():
        key, _, value = line.partition(':')
        if key in ('MemTotal', 'MemAvailable'):
            number, unit = value.split()
            if unit != 'kB':
                raise ValueError(f'unexpected unit for {key}')
            fields[key] = int(number) * 1024
    total, available = fields['MemTotal'], fields['MemAvailable']
    if not 0 <= available <= total or total == 0:
        raise ValueError('inconsistent host memory sample')
    return total, available


def optional_words(path):
    try:
        return path.read_text().split()
    except FileNotFoundError:
        return None


def read_cgroup_limits(proc_root, cgroup_root):
    membership = (proc_root / 'self/cgroup').read_text().splitlines()
    if any(not line.startswith('0::') for line in membership):
        raise ValueError('preflight requires a unified cgroup v2 hierarchy')
    if len(membership) != 1 or not (cgroup_root / 'cgroup.controllers').is_file():
        raise ValueError('unified cgroup v2 hierarchy unavailable at /sys/fs/cgroup')
    # Reject a mount that explicitly omits parents from the visible hierarchy.
    mounts = (proc_root / 'self/mountinfo').read_text().splitlines()
    for line in mounts:
        prefix, separator, suffix = line.partition(' - ')
        if (separator and prefix.split()[3:5] == ['/', '/sys/fs/cgroup']
                and suffix.split()[:1] == ['cgroup2']):
            break
    else:
        raise ValueError('a complete cgroup v2 mount at /sys/fs/cgroup is required')
    group = Path(membership[0].removeprefix('0::'))
    if not group.is_absolute() or '..' in group.parts:
        raise ValueError('cgroup path is outside the visible hierarchy')
    root = cgroup_root.resolve(strict=True)
    leaf = (root / group.relative_to('/')).resolve(strict=True)
    if not leaf.is_relative_to(root) or not leaf.is_dir():
        raise ValueError('cgroup membership directory unavailable')

    cpu_limits = []
    memory_limits = []
    for directory in (leaf, *leaf.parents):
        cpu = optional_words(directory / 'cpu.max')
        if cpu is not None:
            quota, period_text = cpu
            period = int(period_text)
            if period <= 0:
                raise ValueError('invalid cgroup CPU period')
            if quota != 'max':
                quota_us = int(quota)
                if quota_us < 0:
                    raise ValueError('invalid cgroup CPU quota')
                cpu_limits.append(quota_us * 1000 // period)
        memory = optional_words(directory / 'memory.max')
        if memory is not None:
            limit, = memory
            if limit != 'max':
                limit_bytes = int(limit)
                current, = (directory / 'memory.current').read_text().split()
                current_bytes = int(current)
                if min(limit_bytes, current_bytes) < 0:
                    raise ValueError('invalid cgroup memory sample')
                memory_limits.append(max(0, limit_bytes - current_bytes))
        if directory == root:
            break
    return min(cpu_limits, default=None), min(memory_limits, default=None)


def assess(work_dir, guest_cpus, guest_memory_mib, additional_disk_mib,
           reserve_cpus, reserve_memory_mib, reserve_disk_mib,
           *, proc_root=Path('/proc'), cgroup_root=Path('/sys/fs/cgroup'),
           affinity=os.sched_getaffinity if hasattr(os, 'sched_getaffinity') else None):
    if affinity is None:
        raise ValueError('preflight requires Linux process affinity')
    if not work_dir.is_dir():
        raise ValueError('work directory must already exist')
    cpu_affinity = len(affinity(0)) * 1000
    if cpu_affinity == 0:
        raise ValueError('no CPUs in the current process affinity mask')
    total_memory, available_memory = read_memory(proc_root)
    cgroup_cpu, cgroup_memory = read_cgroup_limits(proc_root, cgroup_root)
    disk = shutil.disk_usage(work_dir)
    cpu_available = cpu_affinity if cgroup_cpu is None else min(cpu_affinity, cgroup_cpu)
    memory_available = (available_memory if cgroup_memory is None else
                        min(available_memory, cgroup_memory))
    measured = {
        'cpu_affinity_millicpus': cpu_affinity,
        'cgroup_cpu_limit_millicpus': cgroup_cpu,
        'host_memory_total_bytes': total_memory,
        'host_memory_available_bytes': available_memory,
        'cgroup_memory_headroom_bytes': cgroup_memory,
        'filesystem_total_bytes': disk.total,
        'filesystem_available_bytes': disk.free,
    }
    resources = {
        'cpu_millicpus': (cpu_available, guest_cpus * 1000, reserve_cpus * 1000),
        'memory_bytes': (memory_available, guest_memory_mib * MIB, reserve_memory_mib * MIB),
        'disk_bytes': (disk.free, additional_disk_mib * MIB, reserve_disk_mib * MIB),
    }
    checks = {
        key: {'available': available, 'requested': requested, 'reserve': reserve,
              'fits': available >= requested + reserve}
        for key, (available, requested, reserve) in resources.items()
    }
    return {'version': 1, 'scope': 'linux_host_preflight',
            'status': 'fits' if all(check['fits'] for check in checks.values()) else 'over_budget',
            'observed': measured, 'checks': checks}


def nonnegative(text):
    value = int(text)
    if value < 0:
        raise argparse.ArgumentTypeError('value must be nonnegative')
    return value


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work-dir', type=Path, required=True,
                        help='existing directory on the filesystem that will hold the output')
    parser.add_argument('--guest-cpus', type=nonnegative, required=True)
    parser.add_argument('--guest-memory-mib', type=nonnegative, required=True)
    parser.add_argument('--additional-disk-mib', type=nonnegative, required=True,
                        help='peak additional allocated blocks across all outputs on this filesystem')
    parser.add_argument('--reserve-cpus', type=nonnegative, default=1)
    parser.add_argument('--reserve-memory-mib', type=nonnegative, default=2048)
    parser.add_argument('--reserve-disk-mib', type=nonnegative, default=8192)
    args = parser.parse_args()
    try:
        result = assess(**vars(args))
    except (OSError, ValueError, KeyError) as error:
        print(f'preflight unavailable: {error}', file=sys.stderr)
        return 2
    print(json.dumps(result, indent=2))
    return 0 if result['status'] == 'fits' else 1


if __name__ == '__main__':
    sys.exit(main())

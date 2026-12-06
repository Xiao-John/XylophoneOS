#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Sample a Linux cgroup's direct processes for a bounded startup observation."""
import argparse
import json
import time
from pathlib import Path


def process_sample(pid):
    proc = Path('/proc') / str(pid)
    before = (proc / 'stat').read_text().rsplit(')', 1)[1].split()
    identity = before[19]
    status = dict(line.split(':', 1) for line in (proc / 'status').read_text().splitlines())
    pss = next((int(line.split()[1]) for line in (proc / 'smaps_rollup').read_text().splitlines()
                if line.startswith('Pss:')), 0)
    fds = 0
    for _ in (proc / 'fd').iterdir():
        fds += 1
        if fds > 4096:
            raise ValueError('per-process FD observation limit exceeded')
    mapped = set()
    for i, line in enumerate((proc / 'maps').read_text().splitlines()):
        if i >= 4096:
            raise ValueError('mapping observation limit exceeded')
        fields = line.split(maxsplit=5)
        if len(fields) == 6 and fields[5].startswith('/'):
            mapped.add(fields[5])
    exe = str((proc / 'exe').readlink())
    after = (proc / 'stat').read_text().rsplit(')', 1)[1].split()
    if identity != after[19]:
        raise ValueError('PID identity changed')
    return {'pid': pid, 'start_ticks': int(identity), 'ppid': int(before[1]), 'exe': exe,
            'threads': int(status['Threads']), 'fds': fds,
            'rss_kib': int(status.get('VmRSS', '0 kB').split()[0]), 'pss_kib': pss}, mapped


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--cgroup', required=True, type=Path)
    p.add_argument('--seconds', type=int, default=30)
    p.add_argument('--output', required=True, type=Path)
    a = p.parse_args()
    if not 1 <= a.seconds <= 60:
        p.error('seconds must be 1..60')
    cgroup = a.cgroup.resolve(strict=True)
    cgroup.relative_to(Path('/sys/fs/cgroup'))
    started = time.monotonic()
    deadline = started + a.seconds
    end_reason = "time_budget"
    peaks = dict(processes=0, threads=0, fds=0, rss_kib=0, pss_kib=0, cgroup_bytes=0)
    seen, mappings = {}, set()
    count = incomplete = 0
    while time.monotonic() < deadline:
        try:
            pids = sorted(set(map(int, (cgroup / 'cgroup.procs').read_text().split())))
        except FileNotFoundError:
            end_reason = "cgroup_disappeared"
            break
        if len(pids) > 256:
            raise ValueError('process observation limit exceeded')
        total = dict(processes=0, threads=0, fds=0, rss_kib=0, pss_kib=0)
        for pid in pids:
            try:
                row, paths = process_sample(pid)
                seen[str(pid)+':'+str(row['start_ticks'])] = row
                mappings.update(paths)
                if len(seen) > 4096 or len(mappings) > 4096:
                    raise ValueError("cumulative observation limit exceeded")
                total['processes'] += 1
                for k in ('threads', 'fds', 'rss_kib', 'pss_kib'):
                    total[k] += row[k]
            except (FileNotFoundError, ProcessLookupError, PermissionError):
                incomplete += 1
        try:
            total['cgroup_bytes'] = int((cgroup / 'memory.current').read_text())
        except FileNotFoundError:
            total['cgroup_bytes'] = 0
        for k, v in total.items():
            peaks[k] = max(peaks[k], v)
        count += 1
        time.sleep(0.2)
    result = dict(version=1, status='sampled_subset', requested_seconds=a.seconds,
                  samples=count, observed_seconds=time.monotonic()-started, end_reason=end_reason,
                  incomplete_process_samples=incomplete, sampled_maxima=peaks,
                  last_seen_processes=list(seen.values()), mapped_paths=sorted(mappings),
                  limitations=['200 ms polling misses short-lived processes and peaks',
                               'direct cgroup members only; nested groups excluded',
                               'process reads are sequential, not an atomic tree snapshot',
                               'RSS sums double-count shared pages; PSS preferred',
                               'mapped paths are observations, not a complete dependency closure'])
    with a.output.open('x') as output:
        json.dump(result, output, indent=2)
        output.write('\n')


if __name__ == '__main__':
    main()

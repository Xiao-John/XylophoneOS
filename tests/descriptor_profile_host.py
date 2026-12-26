#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check installed resource profiles and actual public libc query implementations."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from resource_capacity_manifest import resource_capacity_manifest_entry, write_resource_profile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    overlay = ROOT / 'src/ports/glibc/sysdeps/xos'
    sources = ['tests/descriptor_profile_host.py',
               'tests/fixtures/file_semantics/descriptor_queries.c',
               'tests/fixtures/glibc_g3/host_aliases.h',
               'scripts/resource_capacity_manifest.py',
               'src/shared/include/xos/resource_capacity.h',
               'src/shared/include/xos/resource_profile.h',
               'src/ports/glibc/sysdeps/xos/getrlimit.c',
               'src/ports/glibc/sysdeps/xos/getdtsz.c',
               'src/ports/glibc/sysdeps/xos/xos_file_limits.h',
               'src/ports/glibc/sysdeps/xos/xos/resource_capacity.h',
               'src/ports/glibc/sysdeps/xos/xos/resource_profile.h']
    before = {p: hashlib.sha256((ROOT / p).read_bytes()).hexdigest() for p in sources}
    report = {'status': 'running', 'scope': 'profile headers and production libc limits',
              'guest': 'not_run_by_this_runner', 'sources': before, 'profiles': []}
    try:
        for capacity in (32, 256, 512):
            build = output / str(capacity)
            build.mkdir()
            policy = resource_capacity_manifest_entry(capacity)
            header = write_resource_profile(build / 'include', capacity)
            binary = build / 'queries'
            command = [os.environ.get('CC', 'cc'), '-std=c11', '-D_GNU_SOURCE',
                       '-O2', '-Wall', '-Wextra', '-Werror',
                       '-D__getrlimit=xos_test_getrlimit',
                       '-D__getdtablesize=xos_test_getdtablesize',
                       '-include', str(ROOT / sources[2]),
                       '-I', str(build / 'include'), '-I', str(overlay),
                       str(overlay / 'getrlimit.c'), str(overlay / 'getdtsz.c'),
                       str(ROOT / sources[1]), '-o', str(binary)]
            subprocess.run(command, check=True)
            run = subprocess.run([str(binary)], capture_output=True, text=True)
            (build / 'run.log').write_text(run.stdout + run.stderr)
            run.check_returncode()
            report['profiles'].append({'capacity': capacity, 'status': 'passed',
                'policy': policy, 'header_sha256': hashlib.sha256(header.read_bytes()).hexdigest(),
                'output': run.stdout})
            print(run.stdout, end='')
        invalid = []
        for value in (0, 31, 33, 513, -32, True, '512'):
            try:
                resource_capacity_manifest_entry(value)
            except ValueError:
                invalid.append(value)
            else:
                raise ValueError(f'invalid profile accepted: {value!r}')
        report['invalid_profiles_rejected'] = invalid
        report['default_descriptors'] = resource_capacity_manifest_entry()['descriptors']
        if report['default_descriptors'] != 256:
            raise ValueError('default compatibility profile changed')
        after = {p: hashlib.sha256((ROOT / p).read_bytes()).hexdigest() for p in sources}
        if before != after:
            raise ValueError('source inputs changed')
        report['status'] = 'passed'
    except Exception as error:
        report['status'] = 'failed'
        report['error'] = str(error)
        raise
    finally:
        (output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    main()

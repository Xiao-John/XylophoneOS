#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise production cache and fault recovery through controlled syscall seams."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

from kernel_process_wait_race_test import definition

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path,
                        default=ROOT / 'src/user/programs/file_page_cache.cpp')
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    source = args.source.read_text()
    types = ('struct backing', 'struct cache_entry', 'class resident_cache')
    declarations = '\n'.join(definition(source, name).rstrip() + ';' for name in types)
    faults = '\n'.join(definition(source, signature) for signature in (
        'bool files_alive(u64 current) const',
        'void answer_fault(const backing& item, u64 cookie, resident_cache& cache)',
    ))
    with tempfile.TemporaryDirectory(prefix='xos_file_page_cache_host_') as temporary:
        build = Path(temporary)
        (build / 'resident_cache.inc').write_text(declarations)
        (build / 'provider_fault.inc').write_text(faults)
        binary = build / 'file_page_cache_host'
        command = [os.environ.get('CXX', 'c++'), '-std=c++20', '-O1', '-g',
                   '-Wall', '-Wextra', '-Wconversion', '-Wshadow', '-Werror',
                   '-I', str(build), '-I', str(ROOT / 'src/shared/include'),
                   '-I', str(ROOT / 'src/user/include'), '-I', str(ROOT / 'src/user/sdk'),
                   str(ROOT / 'tests/fixtures/file_pager/file_page_cache_host.cpp'), '-o', str(binary)]
        if args.sanitize:
            command[1:1] = ['-fsanitize=address,undefined', '-fno-sanitize-recover=all']
        subprocess.run(command, check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == '__main__':
    main()

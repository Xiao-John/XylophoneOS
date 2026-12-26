#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run the production controlled-frame helper against host boundary cases."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sanitize', action='store_true',
                        help='enable AddressSanitizer and UndefinedBehaviorSanitizer')
    args = parser.parse_args()
    compiler = shlex.split(os.environ.get('CXX', 'c++'))
    if not compiler:
        parser.error('CXX must name a compiler')
    with tempfile.TemporaryDirectory(prefix='xos_mwh_frames_') as temporary:
        executable = Path(temporary) / 'probe'
        command = compiler + ['-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                              '-I', str(root / 'src/shared/include'),
                              '-I', str(root / 'src/kernel/include'),
                              str(root / 'tests/mwh_context_frames_host.cpp'),
                              '-o', str(executable)]
        if args.sanitize:
            command += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer']
        subprocess.run(command, check=True, timeout=60)
        environment = os.environ.copy()
        if args.sanitize:
            environment['ASAN_OPTIONS'] = environment.get('ASAN_OPTIONS', '') + ':halt_on_error=1'
            environment['UBSAN_OPTIONS'] = environment.get('UBSAN_OPTIONS', '') + ':halt_on_error=1'
        subprocess.run([str(executable)], check=True, timeout=60, env=environment)
        print('MWH_FRAME_HOST mode=' + ('asan_ubsan' if args.sanitize else 'ordinary') + ' PASS')


if __name__ == '__main__':
    main()

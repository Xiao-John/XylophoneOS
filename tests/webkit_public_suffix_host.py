#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise ClarkE's PSL lookup on the host using the verified target data."""

import argparse
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / 'src/ports/webkit/page'))
import build_platform as backend
import link_local_page as link


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument('--qtbase-archive', type=Path, required=True)
    parser.add_argument('--cxx', default='c++')
    args = parser.parse_args()
    inputs = link.input_set()
    expected = backend.source_inputs(inputs)
    source = root / 'tests/fixtures/webkit/public_suffix_host.cpp'
    inputs.bind(source)
    with TemporaryDirectory(prefix='xos_psl_') as name:
        temporary = Path(name)
        vendor = temporary / 'libpsl'
        backend.extract_lookup(args.qtbase_archive, vendor, expected, inputs)
        for options in ((), ('-fsanitize=address,undefined', '-fno-sanitize-recover=all')):
            program = temporary / 'psl'
            subprocess.run([args.cxx, '-std=c++20', '-Wall', '-Wextra', '-Werror', '-pedantic',
                            *options, '-I', backend.platform, '-I', vendor, source,
                            backend.platform / 'public_suffix.cpp', '-o', program], check=True)
            subprocess.run([program], check=True)
        inputs.recheck()


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the native sys88 one-use consent and local release guest probe."""
import argparse
from pathlib import Path
from build_ipc_exec_probe import INPUTS as COMMON_INPUTS, build_probe

INPUTS = ('tests/fixtures/ipc_v1/profile_delegation_probe.cpp', *COMMON_INPUTS[1:],
          'scripts/build_ipc_profile_delegation_probe.py', 'src/user/include/xos/file_client.hpp', 'tests/fixtures/ipc_v1/delegation_probe.cpp')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sdk', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    build_probe(args.sdk, args.output, source=INPUTS[0], extra_inputs=INPUTS[-3:],
                binary_name='ipc_delegation_probe.elf')


if __name__ == '__main__':
    main()

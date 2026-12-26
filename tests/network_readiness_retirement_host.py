#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the production readiness-page retention policy with bounded grants."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]
INPUTS = ('tests/network_readiness_retirement_host.py',
          'tests/fixtures/network/readiness_retirement_host.cpp',
          'src/user/network/readiness_pages.hpp',
          'src/shared/include/xos/net_service_abi.hpp',
          'src/shared/include/xos/ipc_peer_budget_abi.hpp')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve(); out.mkdir(parents=True, exist_ok=True)
    inputs = {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in INPUTS}
    binary = out / 'readiness_retirement_host'
    command = [os.environ.get('CXX', 'c++'), '-std=c++20', '-O1', '-g',
               '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
               '-fno-sanitize-recover=all', '-fno-omit-frame-pointer',
               '-I', str(ROOT / 'src/shared/include'), '-I', str(ROOT / 'src/user'),
               str(ROOT / INPUTS[1]), '-o', str(binary)]
    subprocess.run(command, check=True, timeout=60)
    subprocess.run([str(binary)], check=True, timeout=20)
    if inputs != {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in INPUTS}:
        raise RuntimeError('inputs changed during qualification')
    (out / 'result.json').write_text(json.dumps({
        'status': 'pass', 'guest_qualification': 'not_run', 'inputs': inputs,
        'sanitizers': ['address', 'undefined'], 'asan_options': os.environ.get('ASAN_OPTIONS', ''),
        'checks': ['original_ancestor_charge', 'unrelated_tree_progress',
                   'external_mapping_retention', 'busy_release_retention', 'final_reference_reclamation'],
    }, indent=2) + '\n')


if __name__ == '__main__':
    main()

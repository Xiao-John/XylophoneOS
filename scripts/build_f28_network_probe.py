#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the bounded F28 native probe against its actual system SDK."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess

from toolchain import audit, tool
from xos_app import tree_receipt

ROOT = Path(__file__).resolve().parents[1]
HEADERS = ('src/user/include/xos/net_transport.hpp',
           'src/user/include/xos/net_service_client.hpp',
           'src/shared/include/xos/net_service_abi.hpp',
           'src/user/include/xos/ipc_v1.hpp', 'src/shared/include/xos/ipc_v1_abi.hpp',
           'src/user/include/xos/sdk.hpp', 'src/shared/include/xos/process_abi.hpp',
           'src/shared/include/xos/process_budget_abi.hpp',
           'src/shared/include/xos/ipc_peer_budget_abi.hpp')
INPUTS = ('tests/fixtures/network/f28_network_probe.cpp',
          'scripts/build_f28_network_probe.py', *HEADERS)
BINARY = 'f28_network_probe.elf'


def sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def empty_output(path):
    raw = path.expanduser().absolute()
    if any(part.is_symlink() for part in (raw, *raw.parents)):
        raise ValueError('output path must not use symlinks')
    out = raw.resolve()
    if out == ROOT or ROOT in out.parents:
        raise ValueError('output must be outside the source tree')
    if out.exists() and (not out.is_dir() or any(out.iterdir())):
        raise ValueError('output must be an empty directory')
    out.mkdir(parents=True, exist_ok=True)
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sdk', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    sdk, out = args.sdk.resolve(strict=True), empty_output(args.output)
    sources = {name: sha(ROOT / name) for name in INPUTS}
    for name in HEADERS:
        if sha(sdk / 'include/xos' / Path(name).name) != sources[name]:
            raise ValueError('rebuild SDK: header differs from source: ' + name)
    sdk_hash = tree_receipt(sdk)[0]
    runtime = ('crt0.o', 'user.ld', 'lib/libxos.a', 'lib/libxos_loader.a')
    binary = out / BINARY
    command = [tool('g++'), '-std=c++20', '-Os', '-g', '-Wall', '-Wextra', '-Werror',
               '-Wconversion', '-Wshadow', '-ffreestanding', '-fno-exceptions', '-fno-rtti',
               '-fno-threadsafe-statics', '-fno-use-cxa-atexit', '-fno-unwind-tables',
               '-fno-asynchronous-unwind-tables', '-fno-stack-protector', '-fno-pic', '-fno-pie',
               '-mno-red-zone', '-mgeneral-regs-only', '-nostdinc++',
               '-ffunction-sections', '-fdata-sections', '-idirafter', str(sdk / 'include'),
               str(ROOT / INPUTS[0]), '-nostdlib', '-static', '-no-pie',
               '-Wl,--gc-sections,--build-id=none,--no-undefined,--fatal-warnings,-z,noexecstack,-z,max-page-size=4096',
               '-T', str(sdk / 'user.ld'), str(sdk / 'crt0.o'), '-Wl,--start-group',
               str(sdk / 'lib/libxos.a'), str(sdk / 'lib/libxos_loader.a'), '-Wl,--end-group',
               '-o', str(binary)]
    report = {'status': 'failed', 'guest': 'not_run', 'sources': sources,
              'sdk_tree_sha256': sdk_hash, 'commands': [command], 'libc_linked': False,
              'runtime_inputs': {name: sha(sdk / name) for name in runtime}}
    try:
        report['toolchain'] = audit()
        with (out / 'build.log').open('w') as log:
            subprocess.run(command, check=True, stdout=log, stderr=subprocess.STDOUT)
            subprocess.run([tool('objcopy'), '--strip-debug', str(binary)], check=True,
                           stdout=log, stderr=subprocess.STDOUT)
        if binary.stat().st_size > 131072:
            raise ValueError('fixture exceeds the bounded native image profile')
        if sources != {name: sha(ROOT / name) for name in INPUTS} or sdk_hash != tree_receipt(sdk)[0]:
            raise ValueError('fixture or SDK input changed during compilation')
        report.update(status='built_not_run', artifacts={BINARY: sha(binary)})
    finally:
        (out / 'receipt.json').write_text(json.dumps(report, indent=2) + '\n')
    print(out / 'receipt.json')


if __name__ == '__main__':
    main()
